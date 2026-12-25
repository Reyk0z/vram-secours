# releve-pc.ps1 - Phase 0 - LECTURE SEULE
# Ce script lit des informations et les affiche. Il n'installe rien,
# ne modifie aucun reglage et ne cree aucun fichier.
# Il ne releve ni nom d'utilisateur, ni nom du PC, ni numero de serie.
# Compatible Windows PowerShell 5.1. Droits administrateur non necessaires.
# (Texte sans accents expres, pour un affichage correct partout.)

$ErrorActionPreference = 'Stop'

function Titre($texte) {
    ''
    '=== ' + $texte + ' ==='
}

function Go($octets) {
    '{0:N1} Go' -f ([double]$octets / 1GB)
}

# Execute une lecture. Si elle echoue, l'indique et continue.
function Lire($nom, [scriptblock]$bloc) {
    try {
        & $bloc
    } catch {
        $nom + ' : NON DISPONIBLE (' + $_.Exception.Message.Trim() + ')'
    }
}

'RELEVE PC - PHASE 0 (lecture seule)'
'Date : ' + (Get-Date -Format 'yyyy-MM-dd HH:mm')

Titre 'WINDOWS'
Lire 'Windows' {
    $os = Get-CimInstance Win32_OperatingSystem
    $cv = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    'Edition       : ' + $os.Caption + ' (' + $os.OSArchitecture + ')'
    'Version       : ' + $cv.DisplayVersion + ' - build ' + $cv.CurrentBuild + '.' + $cv.UBR
    'Demarre depuis: ' + $os.LastBootUpTime.ToString('yyyy-MM-dd HH:mm')
}

Titre 'PROCESSEUR ET CARTE MERE'
Lire 'Processeur' {
    foreach ($c in Get-CimInstance Win32_Processor) {
        'Processeur    : ' + $c.Name.Trim() + ' - ' + $c.NumberOfCores + ' coeurs'
    }
}
Lire 'Carte mere' {
    $b = Get-CimInstance Win32_BaseBoard
    'Carte mere    : ' + $b.Manufacturer + ' ' + $b.Product
}

Titre 'CARTE GRAPHIQUE'
Lire 'Carte graphique' {
    foreach ($g in Get-CimInstance Win32_VideoController) {
        'Carte         : ' + $g.Name + ' - pilote ' + $g.DriverVersion
    }
}
Lire 'VRAM (registre)' {
    # Win32_VideoController plafonne la VRAM a 4 Go : on lit la vraie valeur ici.
    $base = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}'
    $trouve = $false
    foreach ($cle in Get-ChildItem $base -ErrorAction SilentlyContinue) {
        $p = Get-ItemProperty $cle.PSPath -ErrorAction SilentlyContinue
        $taille = $p.'HardwareInformation.qwMemorySize'
        if ($taille) {
            $trouve = $true
            'VRAM totale   : ' + (Go $taille) + ' - ' + $p.DriverDesc
        }
    }
    if (-not $trouve) { 'VRAM totale   : NON TROUVEE dans le registre' }
}
Lire 'VRAM utilisee' {
    foreach ($m in Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUAdapterMemory) {
        'VRAM utilisee : ' + (Go $m.DedicatedUsage) + ' dediee, ' + (Go $m.SharedUsage) + ' partagee (en RAM)'
    }
}
Lire 'nvidia-smi' {
    $smi = Join-Path $env:SystemRoot 'System32\nvidia-smi.exe'
    if (Test-Path $smi) {
        $champs = 'name,memory.total,memory.used,driver_version,pcie.link.gen.max,pcie.link.width.max'
        'nvidia-smi    : (' + $champs + ')'
        foreach ($ligne in & $smi "--query-gpu=$champs" '--format=csv,noheader') { '                ' + $ligne }
    } else {
        'nvidia-smi    : absent (normal si la carte n est pas une Nvidia)'
    }
}

Titre 'MEMOIRE RAM'
Lire 'Barrettes' {
    $barrettes = @(Get-CimInstance Win32_PhysicalMemory)
    $total = ($barrettes | Measure-Object Capacity -Sum).Sum
    'RAM installee : ' + (Go $total) + ' en ' + $barrettes.Count + ' barrette(s)'
    foreach ($r in $barrettes) {
        $type = switch ([int]$r.SMBIOSMemoryType) {
            26 { 'DDR4' }
            34 { 'DDR5' }
            30 { 'LPDDR4' }
            35 { 'LPDDR5' }
            default { 'type ' + $r.SMBIOSMemoryType }
        }
        '  - ' + (Go $r.Capacity) + ' ' + $type + ' a ' + $r.ConfiguredClockSpeed + ' MT/s'
    }
}
Lire 'Emplacements' {
    $slots = (Get-CimInstance Win32_PhysicalMemoryArray | Measure-Object MemoryDevices -Sum).Sum
    'Emplacements  : ' + $slots + ' au total'
}
Lire 'Utilisation' {
    $os = Get-CimInstance Win32_OperatingSystem
    'RAM libre     : ' + (Go ($os.FreePhysicalMemory * 1KB)) + ' sur ' + (Go ($os.TotalVisibleMemorySize * 1KB))
    $m = Get-CimInstance Win32_PerfFormattedData_PerfOS_Memory
    'Memoire promise (commit) : ' + (Go $m.CommittedBytes) + ' sur une limite de ' + (Go $m.CommitLimit)
}

Titre 'DISQUES'
Lire 'Disques physiques' {
    foreach ($d in Get-PhysicalDisk) {
        'Disque        : ' + $d.FriendlyName + ' - ' + $d.MediaType + ' ' + $d.BusType + ' - ' + (Go $d.Size) + ' - etat ' + $d.HealthStatus
    }
}
Lire 'Volumes' {
    foreach ($v in Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=3') {
        'Volume ' + $v.DeviceID + '     : ' + (Go $v.FreeSpace) + ' libres sur ' + (Go $v.Size) + ' (' + $v.FileSystem + ')'
    }
}

Titre 'PAGEFILE'
Lire 'Pagefile' {
    'Gere automatiquement par Windows : ' + (Get-CimInstance Win32_ComputerSystem).AutomaticManagedPagefile
    $pf = @(Get-CimInstance Win32_PageFileUsage)
    if ($pf.Count -eq 0) { 'Aucun pagefile actif' }
    foreach ($p in $pf) {
        $p.Name + ' : ' + $p.AllocatedBaseSize + ' Mo, utilise ' + $p.CurrentUsage + ' Mo, pic ' + $p.PeakUsage + ' Mo'
    }
}

Titre 'SECURITE ET VANGUARD (simple lecture)'
Lire 'Secure Boot' {
    $s = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State'
    'Secure Boot   : ' + $(if ($s.UEFISecureBootEnabled -eq 1) { 'actif' } else { 'inactif' })
}
Lire 'Integrite memoire' {
    $dg = Get-CimInstance -Namespace 'root\Microsoft\Windows\DeviceGuard' -ClassName Win32_DeviceGuard
    'Integrite de la memoire (HVCI) : ' + $(if ($dg.SecurityServicesRunning -contains 2) { 'active' } else { 'inactive' })
}
Lire 'Pilotes' {
    # vgk = Vanguard. Les autres sont des pilotes de disque virtuel, ou l'iSCSI integre a Windows.
    $noms = 'vgk', 'ImDisk', 'phdskmnt', 'WinFsp', 'WinSpd', 'MSiSCSI'
    $services = @(Get-CimInstance Win32_BaseService)
    foreach ($n in $noms) {
        $x = @($services | Where-Object { $_.Name -like ($n + '*') })
        if ($x.Count -eq 0) { $n + ' : absent' }
        foreach ($s in $x) { $s.Name + ' : ' + $s.State + ' (demarrage ' + $s.StartMode + ')' }
    }
}

Lire 'Pilote iSCSI' {
    # Le composant de Windows qui servirait a creer le disque P:
    $f = Join-Path $env:SystemRoot 'System32\drivers\msiscsi.sys'
    if (Test-Path $f) {
        $sig = Get-AuthenticodeSignature $f
        'msiscsi.sys   : version ' + (Get-Item $f).VersionInfo.ProductVersion + ', signature ' + $sig.Status + ', signe par ' + $sig.SignerCertificate.Subject
    } else { 'msiscsi.sys   : absent' }
}

''
'=== FIN DU RELEVE ==='
