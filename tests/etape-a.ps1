# etape-a.ps1 - tests de l'etape A, UNIQUEMENT sur une machine jetable de GitHub Actions.
# VRAM simulee par de la RAM : ne prouve ni la vitesse, ni le fonctionnement sur une carte graphique.
param([ValidateSet('normal', 'sans-doublure')][string]$Scenario = 'normal', [int]$Machine = 1)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true') { 'REFUS : ce script modifie le pagefile. Il ne tourne que sur GitHub Actions.'; exit 1 }

$racine = Split-Path $PSScriptRoot
$sortie = Join-Path $racine 'resultats'
New-Item -ItemType Directory -Force $sortie | Out-Null
$journal = Join-Path $sortie 'resultats.txt'
$iqn = 'iqn.2026-12.local.vram-secours:disque0'
$disque = Join-Path $racine 'disque.exe'
$outils = Join-Path $racine 'outils.exe'
$ssd = 'C:\vram-secours.bin'
$script:echecs = 0

function Note($t) { foreach ($l in @($t)) { $x = '{0:HH:mm:ss} {1}' -f (Get-Date), $l; Write-Host $x; Add-Content $journal $x } }
function Bilan($nom, $ok, $detail) {
    if (-not $ok) { $script:echecs++ }
    Note ('{0} {1} - {2}' -f $(if ($ok) { '[REUSSI]' } else { '[ECHEC] ' }), $nom, $detail)
}
function Commande($q) {
    try {
        $c = [Net.Sockets.TcpClient]::new('127.0.0.1', 3261); $f = $c.GetStream(); $f.ReadTimeout = 90000
        $b = [Text.Encoding]::ASCII.GetBytes($q); $f.Write($b, 0, $b.Length)
        $r = [IO.StreamReader]::new($f).ReadToEnd().Trim(); $c.Close(); $r
    } catch { 'pas de reponse : ' + $_.Exception.Message }
}
function Lance($nom, $plus) {
    # Lance hors de l'arbre GitHub Actions : sinon GitHub attend ce programme, puis le tue en fin de test.
    $avant = @(Get-Process disque -ErrorAction SilentlyContinue | ForEach-Object Id)
    $l = 'cmd.exe /c ""{0}" --fichier {1} --taille-mo 1152 --vram-mo 1152 {2} > "{3}\{4}.txt" 2>&1"' -f $disque, $ssd, $plus, $sortie, $nom
    Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $l; CurrentDirectory = $racine } | Out-Null
    for ($i = 0; $i -lt 60; $i++) {
        $x = Get-Process disque -ErrorAction SilentlyContinue | Where-Object { $_.Id -notin $avant } | Select-Object -First 1
        if ($x) { return $x.Id }
        Start-Sleep -Milliseconds 500
    }
    throw "le programme $nom ne demarre pas"
}
function Garde {
    # Copie les resultats dans la branche "resultats" du depot.
    $dest = Join-Path $env:RUNNER_TEMP 'garde'
    if (-not (Test-Path $dest)) {
        git clone -q --no-checkout --depth 1 "https://x-access-token:$($env:JETON)@github.com/$($env:GITHUB_REPOSITORY)" $dest
        git -C $dest config user.name 'tests-etape-a'; git -C $dest config user.email 'tests-etape-a@users.noreply.github.com'
        git -C $dest fetch -q origin resultats 2>$null
        if ($LASTEXITCODE -eq 0) { git -C $dest checkout -q -B resultats FETCH_HEAD } else { git -C $dest checkout -q --orphan resultats; git -C $dest rm -rfq --cached . }
    }
    $la = Join-Path $dest "etape-a/essai-$($env:GITHUB_RUN_NUMBER)-$Scenario-$Machine"
    New-Item -ItemType Directory -Force $la | Out-Null
    Copy-Item "$sortie\*" $la -Force
    git -C $dest add etape-a; git -C $dest commit -qm "Essai $($env:GITHUB_RUN_NUMBER) $Scenario machine $Machine"
    for ($i = 0; $i -lt 5; $i++) { git -C $dest push -q origin resultats; if ($LASTEXITCODE -eq 0) { return }; Start-Sleep 3; git -C $dest pull -q --rebase origin resultats }
}
function Attends($fichier, $texte, $s) {
    for ($i = 0; $i -lt $s * 2; $i++) { if ((Get-Content $fichier -Raw -ErrorAction SilentlyContinue) -match $texte) { return $true }; Start-Sleep -Milliseconds 500 }
    $false
}

Note "=== ETAPE A, scenario $Scenario - GITHUB ACTIONS - VRAM SIMULEE PAR DE LA RAM ==="
$os = Get-CimInstance Win32_OperatingSystem
Note ('Machine : {0}, build {1}, {2}, {3} coeurs' -f $os.Caption, $os.Version, $env:PROCESSOR_ARCHITECTURE, $env:NUMBER_OF_PROCESSORS)
Note (& $outils memoire)

# --- Test 1 : le disque
$sert = Lance 'principal' ''
if (-not (Attends "$sortie\principal.txt" "a l'ecoute" 90)) { Bilan 'Test 1 disque' $false 'le programme ne demarre pas'; Note (Get-Content "$sortie\principal.txt"); exit 1 }
Start-Service MSiSCSI
New-IscsiTargetPortal -TargetPortalAddress 127.0.0.1 -TargetPortalPortNumber 3260 | Out-Null
Connect-IscsiTarget -NodeAddress $iqn -IsPersistent $false | Out-Null
$d = $null
for ($i = 0; $i -lt 40 -and -not $d; $i++) { $d = Get-Disk | Where-Object { $_.BusType -eq 'iSCSI' -and $_.FriendlyName -like 'VRAMSEC*' }; Start-Sleep -Milliseconds 500 }
if (-not $d) { Bilan 'Test 1 disque' $false 'Windows ne voit pas le disque'; Note (Get-Disk | Out-String); exit 1 }
Note ('Windows voit : {0}, {1} Mo, disque {2}' -f $d.FriendlyName, [int]($d.Size / 1MB), $d.Number)
if ($d.IsOffline) { Set-Disk -Number $d.Number -IsOffline $false }
if ($d.IsReadOnly) { Set-Disk -Number $d.Number -IsReadOnly $false }
Initialize-Disk -Number $d.Number -PartitionStyle GPT
New-Partition -DiskNumber $d.Number -UseMaximumSize -DriveLetter P | Format-Volume -FileSystem NTFS -NewFileSystemLabel SECOURS -Confirm:$false | Out-Null
Note (& $outils ecrire P:\essai.bin 300)
$r = & $outils verifier P:\essai.bin 300; $code = $LASTEXITCODE; Note $r
Bilan 'Test 1 disque : ecrire, relire, verifier' ($code -eq 0) '300 Mo'
Note ('Trajet complet, VRAM simulee : ' + (& $outils latence P:\essai.bin 5000))
Note (Commande 'liberer'); Note ('Trajet complet, SSD seul     : ' + (& $outils latence P:\essai.bin 5000)); Note (Commande 'reprendre')
& $outils ecrire C:\essai.bin 300 | Out-Null
Note ('SSD de la machine, direct    : ' + (& $outils latence C:\essai.bin 5000))
Remove-Item P:\essai.bin, C:\essai.bin

if ($Scenario -eq 'normal') { $suivant = Lance 'doublure1' '--doublure'; Bilan 'Doublure prete' (Attends "$sortie\doublure1.txt" 'doublure prete' 20) '' }

# --- Test 2 : le pagefile
$r = & $outils pagefile P:\pagefile.sys 1024; $code = $LASTEXITCODE; Note $r
$liste = & $outils memoire; Note $liste
Bilan 'Test 2 pagefile de 1 Go ajoute, celui d''origine garde' ($code -eq 0 -and ($liste -match 'P:|pagefile').Count -ge 2) 'voir la liste'
if ($code -ne 0) { exit 1 }

# --- RAM pleine
$m = Get-CimInstance Win32_OperatingSystem
$mo = [int]($m.FreePhysicalMemory / 1024) + 900
$avant = Commande 'etat'
Note "Remplissage de $mo Mo, soit 900 Mo de plus que la RAM libre. Avant : $avant"
$duree = if ($Scenario -eq 'normal') { 230 } else { 400 }
$pp = Start-Process $outils -ArgumentList 'pression', $mo, $duree -PassThru -WindowStyle Hidden -RedirectStandardOutput "$sortie\pression.txt" -RedirectStandardError "$sortie\pression-erreurs.txt"
$null = $pp.Handle
$plein = $false
for ($i = 0; $i -lt 24 -and -not $plein; $i++) { $plein = Attends "$sortie\pression.txt" 'PLEIN|ECHEC' 10; Note ('  remplissage : ' + (Commande 'etat')) }
if (-not $plein) { Bilan 'RAM pleine' $false 'remplissage non termine en 240 s'; Note (Get-Content "$sortie\pression.txt" -Tail 8); exit 1 }
Start-Sleep 20
Note (& $outils memoire); Note (Commande 'etat')
$ligne = @(& $outils memoire) -match 'P:' | Select-Object -First 1
$pic = if ($ligne -match 'pic (\d+) Mo') { [int]$Matches[1] } else { 0 }
Bilan 'RAM pleine, notre pagefile est vraiment utilise' ($pic -gt 50) "pic $pic Mo, Windows repond"

if ($Scenario -eq 'sans-doublure') {
    Note '--- Test 4b : arret force SANS doublure. Un ecran bleu est possible. Derniere ligne lue = dernier signe de vie.'
    Garde
    Stop-Process -Id $sert -Force
    for ($i = 1; $i -le 36; $i++) { Start-Sleep 5; Note ("vivant {0} s apres l'arret ; pression en vie : {1}" -f ($i * 5), (-not $pp.HasExited)) }
    Note (& $outils memoire); Note (Get-Content "$sortie\pression.txt" -Tail 4)
    Note 'Windows a survecu 180 s.'
    Garde
    exit 0
}

# --- Rendre la VRAM pendant l'usage
Note (Commande 'liberer'); foreach ($i in 1..4) { Start-Sleep 15; Note (Commande 'etat') }
Bilan 'VRAM rendue pendant l''usage' (-not $pp.HasExited) 'le pagefile continue sur le SSD ; exactitude verifiee en fin de test'
$r = Commande 'reprendre'; Note $r; Start-Sleep 15; Note (Commande 'etat')
Bilan 'VRAM reprise avec la RAM pleine' ($r -match 'VRAM reprise en' -and -not $pp.HasExited) $r

# --- Test 4 : arret force, avec doublure, trois fois de suite en pleine activite
Note (Commande 'etat')
foreach ($n in 1..3) {
    $t = Get-Date
    Stop-Process -Id $sert -Force
    $ok = Attends "$sortie\doublure$n.txt" 'Windows est connecte' 90
    $s = ((Get-Date) - $t).TotalSeconds
    Start-Sleep 12; Note (Commande 'etat')
    Bilan "Test 4a arret force avec doublure, $n sur 3" ($ok -and -not $pp.HasExited) ('reprise en {0:N1} s, Windows et le programme gourmand continuent' -f $s)
    $sert = $suivant
    if ($n -lt 3) { $m = $n + 1; $suivant = Lance "doublure$m" '--doublure'; if (-not (Attends "$sortie\doublure$m.txt" 'doublure prete' 60)) { Bilan "Doublure $m prete" $false 'pas prete en 60 s' } }
}

if (-not $pp.WaitForExit(300000)) { Bilan 'Exactitude' $false 'la pression ne finit pas'; Note (Get-Content "$sortie\pression.txt" -Tail 5); exit 1 }
$fin = Get-Content "$sortie\pression.txt" -Tail 1; Note $fin
Bilan 'Exactitude de toutes les pages apres tout cela' ($pp.ExitCode -eq 0 -and $fin -match 'DONNEES EXACTES') "code $($pp.ExitCode)"
Note (& $outils memoire)

# --- Test 3 : retirer sans redemarrer
$supprime = $true; try { Remove-Item P:\pagefile.sys -Force } catch { $supprime = $false; Note ('Suppression du pagefile : ' + $_.Exception.Message) }
$deco = $true; try { Disconnect-IscsiTarget -NodeAddress $iqn -Confirm:$false } catch { $deco = $false; Note ('Deconnexion du disque : ' + $_.Exception.Message) }
Note ("[MESURE]  Test 3 retrait sans redemarrer : fichier supprime = $supprime, disque deconnecte = $deco")
Note (& $outils memoire)
Note (Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'iScsiPrt', 'disk', 'Ntfs', 'Microsoft-Windows-Ntfs'; StartTime = $os.LocalDateTime } -MaxEvents 20 -ErrorAction SilentlyContinue | ForEach-Object { 'evenement {0} {1} : {2}' -f $_.ProviderName, $_.Id, ($_.Message -split "`n")[0].Trim() })
Start-Sleep 30
Note "=== FIN : $script:echecs echec(s), Windows repond toujours ==="
Garde
exit $script:echecs
