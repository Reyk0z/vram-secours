# etape-b.ps1 - essai sur une VRAIE carte graphique, uniquement sur un PC Windows LOUE et jetable.
# Sur GitHub Actions : meme script, avec la carte logicielle de Windows (de la RAM), pour chercher les bugs.
# Ne JAMAIS lancer sur un PC personnel : une panne peut figer Windows.
# Texte sans accents : Windows PowerShell 5.1 les abimerait au telechargement.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$gh = $env:GITHUB_ACTIONS -eq 'true'
$base = 'https://raw.githubusercontent.com/Reyk0z/vram-secours/etape-b-programme'
$iqn = 'iqn.2026-12.local.vram-secours:disque0'
$la = if ($gh) { Split-Path $PSScriptRoot } else { 'C:\vram-secours' }
$sortie = Join-Path $la 'resultats'
$journal = Join-Path $sortie 'resultats.txt'
$disque = Join-Path $la 'disque.exe'
$outils = Join-Path $la 'outils.exe'
$mo = if ($gh) { 1152 } else { 4352 }          # disque, et VRAM prise
$depassement = if ($gh) { 900 } else { 2500 }   # Mo demandes au-dela de la RAM libre
$duree = if ($gh) { 40 } else { 60 }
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
function Chiffre($texte, $nom) { if ($texte -match "$nom=([\d.]+)") { [double]$Matches[1] } else { 0 } }
# Un disque et une doublure ; pas l'ouvrier de la carte graphique.
function Serveurs { Get-CimInstance Win32_Process -Filter "Name='disque.exe'" | Where-Object { $_.CommandLine -notmatch '--carte' } | ForEach-Object { $_.ProcessId } }
function Ouvriers { Get-CimInstance Win32_Process -Filter "Name='disque.exe'" | Where-Object { $_.CommandLine -match '--carte' } | ForEach-Object { $_.ProcessId } }
function Lance($nom, $plus) {
    $avant = @(Serveurs)
    $warp = if ($gh) { 'set VRAM_LOGICIELLE=1&& ' } else { '' }
    $l = 'cmd.exe /c "{5}"{0}" --fichier C:\vram-secours.bin --taille-mo {1} --vram-mo {1} {2} > "{3}\{4}.txt" 2>&1"' -f $disque, $mo, $plus, $sortie, $nom, $warp
    Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $l; CurrentDirectory = $la } | Out-Null
    for ($i = 0; $i -lt 60; $i++) {
        $x = @(Serveurs) | Where-Object { $_ -notin $avant } | Select-Object -First 1
        if ($x) { return $x }
        Start-Sleep -Milliseconds 500
    }
    throw "le programme $nom ne demarre pas"
}
function Attends($fichier, $texte, $s) {
    for ($i = 0; $i -lt $s * 2; $i++) { if ((Get-Content $fichier -Raw -ErrorAction SilentlyContinue) -match $texte) { return $true }; Start-Sleep -Milliseconds 500 }
    $false
}
function Garde {
    # GitHub seulement : met les resultats a l'abri dans une branche, au cas ou Windows se fige.
    if (-not $gh) { return }
    $ErrorActionPreference = 'Continue'
    $dest = Join-Path $env:RUNNER_TEMP 'garde'
    if (-not (Test-Path $dest)) {
        git clone -q --no-checkout --depth 1 "https://x-access-token:$($env:JETON)@github.com/$($env:GITHUB_REPOSITORY)" $dest 2>$null
        git -C $dest config user.name 'tests-etape-b'; git -C $dest config user.email 'tests-etape-b@users.noreply.github.com'
        git -C $dest fetch -q origin etape-b-resultats 2>$null
        if ($LASTEXITCODE -eq 0) { git -C $dest checkout -q -B etape-b-resultats FETCH_HEAD 2>$null } else { git -C $dest checkout -q --orphan etape-b-resultats 2>$null; git -C $dest rm -rfq --cached . 2>$null }
    }
    $ou = Join-Path $dest "essai-$($env:GITHUB_RUN_NUMBER)-machine-$($env:NUMERO)"
    New-Item -ItemType Directory -Force $ou | Out-Null
    Copy-Item "$sortie\*" $ou -Force
    git -C $dest add "essai-$($env:GITHUB_RUN_NUMBER)-machine-$($env:NUMERO)" 2>$null
    git -C $dest commit -qm "Essai $($env:GITHUB_RUN_NUMBER), machine $($env:NUMERO)" 2>$null
    for ($i = 0; $i -lt 5; $i++) { git -C $dest push -q origin etape-b-resultats 2>$null; if ($LASTEXITCODE -eq 0) { return }; Start-Sleep 3; git -C $dest pull -q --rebase origin etape-b-resultats 2>$null }
}

function Refus {
    if ($gh) { return $null }
    $qui = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not $qui.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { return 'ouvre PowerShell avec clic droit, "Executer en tant qu''administrateur", puis recommence.' }
    if ((Get-Service vgk, vgc -ErrorAction SilentlyContinue) -or (Test-Path 'C:\Riot Games')) { return 'Valorant ou Vanguard est installe ici : ce n''est pas un PC loue.' }
    $c = Get-CimInstance Win32_ComputerSystem
    if ("$($c.Manufacturer) $($c.Model)" -notmatch 'Amazon|EC2|QEMU|KVM|Virtual|VMware|Xen|OpenStack|Google|Bochs|Proxmox|Nutanix') { return "ce PC ($($c.Manufacturer) $($c.Model)) ne ressemble pas a une machine louee dans le cloud." }
    if ((Get-PSDrive C).Free -lt 12GB) { return 'il faut 12 Go libres sur C:.' }
    if (Get-PSDrive P -ErrorAction SilentlyContinue) { return 'le lecteur P: existe deja : redemarre ce PC loue avant de recommencer.' }
    Write-Host ''
    Write-Host 'Ce test peut figer ce PC. Il doit etre LOUE et ne rien contenir d''important.' -ForegroundColor Yellow
    if ("$(Read-Host 'Tape LOUE pour continuer')".Trim() -ne 'LOUE') { return 'annule, rien n''a ete modifie.' }
}

# Attend la fin d'un programme en donnant signe de vie : la derniere ligne lue dit quand Windows s'est fige.
function Suit($p, $fichier, $s) {
    $t = Get-Date
    while (-not $p.WaitForExit(15000)) {
        $e = Commande 'etat'
        $ici = if ($e -match 'mo_lus') { 'lus {0} Mo, ecrits {1} Mo, en attente {2}, retards {3}' -f (Chiffre $e 'mo_lus'), (Chiffre $e 'mo_ecrits'), (Chiffre $e 'en_attente_ssd'), (Chiffre $e 'retards_carte') } else { '' }
        Write-Host ('{0:HH:mm:ss}    ... en cours, {1:N0} s. {2} {3}' -f (Get-Date), ((Get-Date) - $t).TotalSeconds, @(Get-Content $fichier -Tail 1 -ErrorAction SilentlyContinue)[0], $ici)
        if (((Get-Date) - $t).TotalSeconds -gt $s) { return }
    }
}
# RAM libre + depassement, recalcule a chaque fois : la RAM est toujours vraiment pleine.
function Charge {
    $m = Get-CimInstance Win32_OperatingSystem
    $x = [int]($m.FreePhysicalMemory / 1024) + $depassement
    $max = [int]($m.FreeVirtualMemory / 1024) - 300
    if ($x -gt $max) { Note "  memoire promise limitee : $max Mo au lieu de $x"; $x = $max }
    $x
}
# Rend le nombre d'acces par seconde, RAM pleine.
function Mesure($nom, $texte) {
    $charge = Charge
    $a = Commande 'etat'
    $p = Start-Process $outils -ArgumentList 'attentes', $charge, $duree -PassThru -WindowStyle Hidden -RedirectStandardOutput "$sortie\$nom.txt" -RedirectStandardError "$sortie\$nom-erreurs.txt"
    $null = $p.Handle
    Suit $p "$sortie\$nom.txt" 600
    if (-not $p.HasExited) { Bilan $texte $false 'pas fini en 10 min'; Note (Get-Content "$sortie\$nom.txt" -Tail 3); return $null }
    $b = Commande 'etat'
    $fin = @(Get-Content "$sortie\$nom.txt") -match 'ACCES|ATTENTE|ECHEC'
    Note "--- $texte ($charge Mo)"
    Note $fin
    if ($b -match 'mo_lus') {
        Note ('  passe par nous : {0:N0} Mo ecrits, {1:N0} Mo lus, dont {2:N0} depuis la carte et {3:N0} depuis le SSD ; retards de la carte {4}' -f
            ((Chiffre $b 'mo_ecrits') - (Chiffre $a 'mo_ecrits')), ((Chiffre $b 'mo_lus') - (Chiffre $a 'mo_lus')),
            (((Chiffre $b 'blocs_depuis_vram') - (Chiffre $a 'blocs_depuis_vram')) / 256), (((Chiffre $b 'blocs_depuis_ssd') - (Chiffre $a 'blocs_depuis_ssd')) / 256),
            ((Chiffre $b 'retards_carte') - (Chiffre $a 'retards_carte')))
    }
    Bilan "$texte : pages exactes" ($p.ExitCode -eq 0) "code $($p.ExitCode)"
    Garde
    if ("$fin" -match 'ACCES=(\d+)') { [int]$Matches[1] }
}

function Essai {
    $ou = if ($gh) { 'GITHUB ACTIONS - CARTE LOGICIELLE (DE LA RAM), NE PROUVE PAS LA VITESSE' } else { 'PC LOUE - VRAIE CARTE GRAPHIQUE' }
    Note "=== ETAPE B - $ou ==="
    $os = Get-CimInstance Win32_OperatingSystem; $c = Get-CimInstance Win32_ComputerSystem
    Note ('Machine : {0}, build {1}, {2} {3}, {4} coeurs, {5:N0} Mo de RAM' -f $os.Caption, $os.Version, $c.Manufacturer, $c.Model, $env:NUMBER_OF_PROCESSORS, ($c.TotalPhysicalMemory / 1MB))
    Get-CimInstance Win32_VideoController | ForEach-Object { Note ('Carte graphique : {0}, pilote {1}' -f $_.Name, $_.DriverVersion) }
    Get-PhysicalDisk -ErrorAction SilentlyContinue | ForEach-Object { Note ('Disque : {0}, {1}, {2}, {3:N0} Go' -f $_.FriendlyName, $_.BusType, $_.MediaType, ($_.Size / 1GB)) }
    try { Note ('Compression de memoire de Windows : ' + (Get-MMAgent).MemoryCompression) } catch { Note 'Compression de memoire de Windows : inconnue' }
    Note (& $outils memoire)

    # --- 1 : la carte seule. Aucun risque pour Windows.
    if ($gh) { $env:VRAM_LOGICIELLE = '1' }
    $ErrorActionPreference = 'Continue'
    $r = & $disque --essai-carte --vram-mo $mo 2>&1 | ForEach-Object { "$_" }; $code = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    Note $r
    Bilan '1. La carte : tout ecrire, tout relire, tout verifier' ($code -eq 0) "$mo Mo"
    if ($code) { return }

    # --- Point de comparaison : Windows tout seul, sans rien de nous
    & $outils pression (Charge) 5 | Out-Null       # chasse d'abord tout ce qui dort en RAM
    $seul = Mesure 'windows-seul' 'Windows tout seul, sans nous'

    # --- 2 : le disque
    $sert = Lance 'principal' ''
    if (-not (Attends "$sortie\principal.txt" "a l'ecoute" 300)) { Bilan '2. Disque' $false 'le programme ne demarre pas'; Note (Get-Content "$sortie\principal.txt"); return }
    Start-Service MSiSCSI
    New-IscsiTargetPortal -TargetPortalAddress 127.0.0.1 -TargetPortalPortNumber 3260 | Out-Null
    Connect-IscsiTarget -NodeAddress $iqn -IsPersistent $false | Out-Null
    $d = $null
    for ($i = 0; $i -lt 40 -and -not $d; $i++) { $d = Get-Disk | Where-Object { $_.BusType -eq 'iSCSI' -and $_.FriendlyName -like 'VRAMSEC*' }; Start-Sleep -Milliseconds 500 }
    if (-not $d) { Bilan '2. Disque' $false 'Windows ne voit pas le disque'; return }
    if ($d.IsOffline) { Set-Disk -Number $d.Number -IsOffline $false }
    if ($d.IsReadOnly) { Set-Disk -Number $d.Number -IsReadOnly $false }
    if ($d.PartitionStyle -ne 'RAW') { Clear-Disk -Number $d.Number -RemoveData -Confirm:$false }
    Initialize-Disk -Number $d.Number -PartitionStyle GPT
    New-Partition -DiskNumber $d.Number -UseMaximumSize -DriveLetter P | Format-Volume -FileSystem NTFS -NewFileSystemLabel SECOURS -Confirm:$false | Out-Null
    Note (& $outils ecrire P:\essai.bin 300)
    $r = & $outils verifier P:\essai.bin 300; $code = $LASTEXITCODE; Note $r
    Bilan '2. Disque P: : ecrire, relire, verifier' ($code -eq 0) '300 Mo'
    Attends "$sortie\principal.txt" 'VRAM complete' 60 | Out-Null
    Note ('Trajet complet, depuis la carte : ' + (& $outils latence P:\essai.bin 5000))
    Note (Commande 'liberer'); Note ('Trajet complet, depuis le SSD   : ' + (& $outils latence P:\essai.bin 5000)); Note (Commande 'reprendre')
    foreach ($v in (Get-Volume | Where-Object { $_.DriveType -eq 'Fixed' -and $_.DriveLetter -and $_.DriveLetter -ne 'P' -and $_.SizeRemaining -gt 1GB })) {
        $f = "$($v.DriveLetter):\essai-vram-secours.bin"
        try { & $outils ecrire $f 300 | Out-Null; Note ("Disque $($v.DriveLetter): direct, sans nous     : " + (& $outils latence $f 5000)); Remove-Item $f } catch { }
    }
    Remove-Item P:\essai.bin
    Garde

    # --- 3 : le pagefile
    $suivant = Lance 'doublure1' '--doublure'
    $pret = Attends "$sortie\doublure1.txt" 'doublure prete' 60; Start-Sleep 2
    Note (Get-Content "$sortie\doublure1.txt")
    Bilan '3. Doublure prete' $pret ''
    if (-not $pret) { return }
    $avant = & $outils memoire
    $r = & $outils pagefile P:\pagefile.sys ($mo - 256); $code = $LASTEXITCODE; Note $r
    Note $avant[0]; Note (& $outils memoire)
    Bilan '3. Pagefile ajoute sur P:' ($code -eq 0) "$($mo - 256) Mo"
    if ($code) { return }

    # --- 4 : RAM pleine, avec la carte, sans, puis encore avec
    $avec1 = Mesure 'avec-carte-1' 'Avec la carte'
    Note (@(& $outils memoire) -match 'pagefile')
    Note (Commande 'liberer')
    $sans = Mesure 'sans-carte' 'Notre disque, SSD seul'
    Note (Commande 'reprendre'); Start-Sleep 20
    $avec2 = Mesure 'avec-carte-2' 'Avec la carte, deuxieme fois'
    Note "[MESURE]  Acces par seconde, RAM pleine : Windows seul $seul ; avec la carte $avec1 puis $avec2 ; notre disque sans la carte $sans"
    Garde

    # --- 5 : pannes, RAM pleine
    Note '--- Pannes : le programme est tue 3 fois pendant que la RAM est pleine'
    $pp = Start-Process $outils -ArgumentList 'pression', (Charge), 200 -PassThru -WindowStyle Hidden -RedirectStandardOutput "$sortie\pannes.txt" -RedirectStandardError "$sortie\pannes-erreurs.txt"
    $null = $pp.Handle
    $plein = $false
    for ($i = 0; $i -lt 40 -and -not $plein; $i++) {
        $plein = Attends "$sortie\pannes.txt" 'PLEIN|ECHEC' 10
        Write-Host ('{0:HH:mm:ss}    ... remplissage : {1}' -f (Get-Date), (Commande 'etat'))
    }
    if (-not $plein) { Bilan '5. Pannes' $false 'remplissage non termine en 400 s'; return }
    foreach ($n in 1..3) {
        $t = Get-Date
        Stop-Process -Id $sert -Force
        $ok = Attends "$sortie\doublure$n.txt" 'Windows est connecte' 90
        $s = ((Get-Date) - $t).TotalSeconds
        Start-Sleep 10
        $herite = (Get-Content "$sortie\doublure$n.txt" -Raw) -match 'VRAM heritee'
        Note (Commande 'etat')
        Bilan "5. Programme tue, $n sur 3" ($ok -and $herite -and -not $pp.HasExited) ('reprise en {0:N1} s, VRAM retrouvee intacte par la doublure : {1}' -f $s, $herite)
        $sert = $suivant
        if ($n -lt 3) { $m = $n + 1; $suivant = Lance "doublure$m" '--doublure'; if (-not (Attends "$sortie\doublure$m.txt" 'doublure prete' 90)) { Bilan "Doublure $m prete" $false '' }; Start-Sleep 3 }
        Garde
    }
    # La carte plante a son tour : tout doit continuer par le SSD, puis repartir avec la carte.
    foreach ($o in @(Ouvriers)) { Stop-Process -Id $o -Force }
    Start-Sleep 15
    $e = Commande 'etat'; Note $e
    Bilan '5. Programme de la carte tue : le SSD prend le relais' ($e -match 'mo_lus' -and -not $pp.HasExited) ''
    $r = Commande 'liberer'; $r = Commande 'reprendre'; Note $r; Start-Sleep 10
    $e = Commande 'etat'
    Bilan '5. Carte reprise apres sa panne' ($r -match 'VRAM reprise' -and $e -match 'active=1') ''
    Garde
    Suit $pp "$sortie\pannes.txt" 600
    if (-not $pp.HasExited) { Bilan '5. Exactitude' $false 'la charge ne finit pas'; return }
    $fin = Get-Content "$sortie\pannes.txt" -Tail 1; Note $fin
    Bilan '5. Exactitude de toutes les pages apres les pannes' ($pp.ExitCode -eq 0 -and $fin -match 'DONNEES EXACTES') ''
    Note (& $outils memoire)
    Note (Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'iScsiPrt', 'disk', 'Ntfs', 'Microsoft-Windows-Ntfs', 'Display', 'nvlddmkm'; StartTime = $script:debut } -MaxEvents 15 -ErrorAction SilentlyContinue | ForEach-Object { 'evenement {0} {1} : {2}' -f $_.ProviderName, $_.Id, ($_.Message -split "`n")[0].Trim() })
}

$script:debut = Get-Date
$non = Refus
if ($non) { Write-Host "REFUS : $non" -ForegroundColor Red }
else {
    New-Item -ItemType Directory -Force $sortie | Out-Null
    if (Test-Path $journal) { Remove-Item $journal }
    try {
        if (-not $gh) {
            [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
            foreach ($f in 'disque.exe', 'outils.exe', 'SHA256.txt') { Invoke-WebRequest "$base/$f" -OutFile (Join-Path $la $f) -UseBasicParsing }
            foreach ($l in Get-Content (Join-Path $la 'SHA256.txt')) {
                $h, $f = $l -split '\s+'
                if ((Get-FileHash (Join-Path $la $f)).Hash -ne $h) { throw "le fichier $f est abime ou modifie" }
            }
        }
        Essai
    } catch { Bilan 'Script' $false ($_.Exception.Message + ' ' + $_.InvocationInfo.PositionMessage) }
    Note ('=== FIN : {0} echec(s), en {1:N0} min. Windows repond toujours. ===' -f $script:echecs, ((Get-Date) - $script:debut).TotalMinutes)
    Garde
    if ($gh) { exit $script:echecs }
    $texte = Get-Content $journal -Raw
    [IO.File]::WriteAllText((Join-Path ([Environment]::GetFolderPath('Desktop')) 'resultats.txt'), $texte)
    try { Set-Clipboard -Value $texte } catch { }
    Write-Host ''
    Write-Host 'C''est fini. Les resultats sont COPIES : colle-les dans le chat (Ctrl+V). Ils sont aussi sur le Bureau, dans resultats.txt.' -ForegroundColor Green
    Write-Host 'Garde ce PC allume le temps que je les lise. Ensuite, SUPPRIME la machine : meme eteinte, elle coute.' -ForegroundColor Yellow
}
