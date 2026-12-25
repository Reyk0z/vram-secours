"""Essai rapide sous Linux, sans Windows : parle iSCSI directement au programme.
Usage : python3 tests/essai_local.py CHEMIN_DU_PROGRAMME"""
import os, random, signal, socket, struct, subprocess, sys, tempfile, time

PROG, PORT = os.path.abspath(sys.argv[1]), 33260
TAILLE = 64; VRAM = int(sys.argv[2]) if len(sys.argv) > 2 else 64      # Mo
IQN = "iqn.2026-12.local.vram-secours:disque0"

class Client:
    def __init__(self):
        self.s = socket.create_connection(("127.0.0.1", PORT)); self.s.settimeout(10)
        self.itt, self.cmdsn, self.statsn = 1, 100, 0
        r = self.login(0, 1, ["InitiatorName=iqn.essai", "SessionType=Normal", "TargetName=" + IQN, "AuthMethod=CHAP,None"])
        assert "AuthMethod=None" in r and "TargetPortalGroupTag=1" in r, r
        r = self.login(1, 3, ["HeaderDigest=None,CRC32C", "MaxRecvDataSegmentLength=65536", "InitialR2T=No",
                              "ImmediateData=Yes", "MaxBurstLength=131072", "FirstBurstLength=65536", "X-inconnu=1"])
        assert "InitialR2T=Yes" in r and "X-inconnu=NotUnderstood" in r and "MaxBurstLength=131072" in r, r
    def lis(self, n):
        b = b""
        while len(b) < n:
            m = self.s.recv(n - len(b))
            if not m: raise ConnectionError
            b += m
        return b
    def pdu(self):
        h = self.lis(48); n = int.from_bytes(h[5:8], "big")
        return h, self.lis(n + (-n % 4))[:n]
    def envoie(self, h, d=b""):
        h[5:8] = len(d).to_bytes(3, "big"); self.s.sendall(bytes(h) + d + b"\0" * (-len(d) % 4))
    def login(self, csg, nsg, cles):
        h = bytearray(48); h[0] = 0x43; h[1] = 0x80 | csg << 2 | nsg; h[8:14] = b"\x80abcde"
        struct.pack_into(">I", h, 24, self.cmdsn)
        self.envoie(h, "".join(c + "\0" for c in cles).encode())
        h, d = self.pdu(); assert h[0] == 0x23 and h[36] == 0 and h[1] == (0x80 | csg << 2 | nsg)
        return d.decode().split("\0")
    def cmd(self, cdb, attendu=0, donnees=None, imm=65536):
        self.itt += 1
        h = bytearray(48); h[0] = 1; h[1] = 0x80 | (0x40 if attendu else 0) | (0x20 if donnees else 0)
        struct.pack_into(">II", h, 16, self.itt, len(donnees) if donnees else attendu)
        struct.pack_into(">I", h, 24, self.cmdsn); self.cmdsn += 1
        h[32:32 + len(cdb)] = cdb
        self.envoie(h, donnees[:min(imm, 65536)] if donnees else b"")
        recu = bytearray()
        while True:
            h, d = self.pdu(); op = h[0]
            assert struct.unpack_from(">I", h, 28)[0] == self.cmdsn
            if op == 0x25:
                assert struct.unpack_from(">I", h, 40)[0] == len(recu); recu += d
                if h[1] & 1: return h[3], bytes(recu)
            elif op == 0x21: return h[3], d
            elif op == 0x31:
                ttt = h[20:24]; ou, n = struct.unpack_from(">II", h, 40); fin = ou + n
                while ou < fin:
                    m = min(65536, fin - ou); o = bytearray(48); o[0] = 5; o[1] = 0x80 if ou + m == fin else 0
                    struct.pack_into(">I", o, 16, self.itt); o[20:24] = ttt; struct.pack_into(">I", o, 40, ou)
                    self.envoie(o, donnees[ou:ou + m]); ou += m
            else: raise AssertionError(hex(op))
    def lit(self, lba, n):
        s, d = self.cmd(struct.pack(">BBIBHB", 0x28, 0, lba, 0, n, 0), n * 512); assert s == 0 and len(d) == n * 512, (s, len(d)); return d
    def ecrit(self, lba, d, imm=65536):
        s, _ = self.cmd(struct.pack(">BBQIBB", 0x8a, 0, lba, len(d) // 512, 0, 0), 0, d, imm); assert s == 0, s

def commande(q):
    s = socket.create_connection(("127.0.0.1", PORT + 1)); s.sendall(q.encode()); r = s.recv(600).decode().strip(); s.close(); return r

def activite(c, modele, tours, graine):
    a = random.Random(graine)
    for _ in range(tours):
        n = a.choice([1, 7, 8, 8, 8, 16, 64, 128, 200, 512]); lba = a.randrange(TAILLE * 2048 - n)
        if n >= 8 and a.random() < .8: lba &= ~7
        if a.random() < .5:
            d = a.randbytes(n * 512); c.ecrit(lba, d, a.choice([0, 512, 65536])); modele[lba * 512:lba * 512 + len(d)] = d
        else: assert c.lit(lba, n) == modele[lba * 512:(lba + n) * 512], f"donnee fausse au secteur {lba}"

def tout(c, modele):
    for lba in range(0, TAILLE * 2048, 512): assert c.lit(lba, 512) == modele[lba * 512:(lba + 512) * 512], lba

def lance(*plus): return subprocess.Popen([PROG, "--fichier", f, "--taille-mo", str(TAILLE), "--vram-mo", str(VRAM), "--port", str(PORT), *plus])
def connecte():
    for _ in range(200):
        try: return Client()
        except OSError: time.sleep(.05)
    raise SystemExit("connexion impossible")

f = os.path.join(tempfile.mkdtemp(), "secours.bin"); p1 = lance(); c = connecte(); p2 = lance("--doublure"); time.sleep(.5)
modele = bytearray(TAILLE << 20)
s, d = c.cmd(bytes([0x12, 0, 0, 0, 96, 0]), 96); assert s == 0 and d[8:16] == b"VRAMSEC "
s, d = c.cmd(bytes([0x25] + [0] * 9), 8); assert struct.unpack(">II", d) == (TAILLE * 2048 - 1, 512)
s, d = c.cmd(bytes([0x28, 0, 0xff, 0xff, 0xff, 0xf0, 0, 0, 8, 0]), 4096); assert s == 2 and d[2 + 12] == 0x21
s, d = c.cmd(bytes([0x42] + [0] * 9)); assert s == 2
activite(c, modele, 4000, 1); tout(c, modele); print("1. ecriture et relecture : exact")
print("  ", commande("etat"))
print("  ", commande("liberer")); activite(c, modele, 2000, 2); tout(c, modele); print("2. VRAM liberee en route : exact")
print("  ", commande("reprendre")); activite(c, modele, 2000, 3); tout(c, modele); print("3. VRAM reprise : exact")
activite(c, modele, 300, 9)
for lba in range(0, 40 * 2048, 512): d = random.Random(lba).randbytes(512 * 512); c.ecrit(lba, d); modele[lba * 512:lba * 512 + len(d)] = d
print("   juste avant l'arret :", commande("etat").split("en_attente_ssd=")[1])
p1.send_signal(signal.SIGKILL); t = time.time(); p1.wait(); c = connecte(); print(f"4. programme tue, repris par la doublure en {time.time() - t:.2f} s")
tout(c, modele); activite(c, modele, 2000, 4); tout(c, modele); print("   donnees apres reprise : exact")
print("  ", commande("etat"))
commande("liberer"); tout(c, modele); p3 = lance("--doublure"); time.sleep(.5); activite(c, modele, 500, 5)
p2.send_signal(signal.SIGKILL); p2.wait(); c = connecte(); tout(c, modele); assert "active=0" in commande("etat"); print("5. tue pendant que la VRAM est rendue : exact, VRAM toujours libre")
commande("reprendre"); time.sleep(1); n = commande("etat").split("blocs_depuis_ssd=")[1].split()[0]; tout(c, modele)
print("   blocs lus sur le SSD apres remplissage :", int(commande("etat").split("blocs_depuis_ssd=")[1].split()[0]) - int(n)); p2 = p3
commande("arreter"); assert p2.wait(5) == 0
print("ESSAI LOCAL REUSSI (Linux, VRAM simulee, sans Windows)")
