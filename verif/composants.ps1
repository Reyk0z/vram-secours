# composants.ps1 - quels composants servent a creer P:, qui les a signes, ce qui reste actif, ce qui se retire.
# UNIQUEMENT sur une machine jetable de GitHub Actions. VRAM simulee.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true') { 'REFUS : uniquement sur GitHub Actions.'; exit 1 }
$racine = Split-Path $PSScriptRoot; $sortie = Join-Path $racine 'resultats'; New-Item -ItemType Directory -Force $sortie | Out-Null
$iqn = 'iqn.2026-12.local.vram-secours:disque0'; $outils = "$racine\outils.exe"
function Note($t) { foreach ($l in @($t)) { Write-Host $l; Add-Content "$sortie\composants.txt" $l } }
function Pilotes { Get-CimInstance Win32_SystemDriver | Where-Object State -eq 'Running' | Sort-Object Name }
function Signe($f) {
    $f = $f -replace '^\\\?\?\\', '' -replace '^\\SystemRoot', $env:SystemRoot
    $s = Get-AuthenticodeSignature $f; $v = (Get-Item $f).VersionInfo
    '    fichier {0} | {1} | {2} {3}' -f $f, $v.FileDescription, $v.CompanyName, $v.ProductVersion
    '    signature {0} | type {1} | fichier de Windows : {2}' -f $s.Status, $s.SignatureType, $s.IsOSBinary
    '    signe par {0}' -f $s.SignerCertificate.Subject
    '    certifie par {0}' -f $s.SignerCertificate.Issuer
}
function Commande($q) { $c = [Net.Sockets.TcpClient]::new('127.0.0.1', 3261); $f = $c.GetStream(); $b = [Text.Encoding]::ASCII.GetBytes($q); $f.Write($b, 0, $b.Length); $r = [IO.StreamReader]::new($f).ReadToEnd().Trim(); $c.Close(); $r }
function Lance($nom, $plus) {
    $l = 'cmd.exe /c ""{0}\disque.exe" --fichier C:\vram-secours.bin --taille-mo 1152 --vram-mo 1152 {1} > "{2}\{3}.txt" 2>&1"' -f $racine, $plus, $sortie, $nom
    Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $l; CurrentDirectory = $racine } | Out-Null
}
function Attends($f, $t) { for ($i = 0; $i -lt 120; $i++) { if ((Get-Content $f -Raw -ErrorAction SilentlyContinue) -match $t) { return }; Start-Sleep -Milliseconds 500 }; throw "attente : $t" }
function Branche {
    Lance 'c-principal' ''; Attends "$sortie\c-principal.txt" "a l'ecoute"; Attends "$sortie\c-principal.txt" 'VRAM complete'
    Lance 'c-doublure' '--doublure'; Attends "$sortie\c-doublure.txt" 'doublure prete'
    Start-Service MSiSCSI
    New-IscsiTargetPortal -TargetPortalAddress 127.0.0.1 -TargetPortalPortNumber 3260 | Out-Null
    Connect-IscsiTarget -NodeAddress $iqn -IsPersistent $false | Out-Null
    for ($i = 0; $i -lt 40; $i++) { $d = Get-Disk | Where-Object FriendlyName -like 'VRAMSEC*'; if ($d) { break }; Start-Sleep -Milliseconds 500 }
    if ($d.IsOffline) { Set-Disk -Number $d.Number -IsOffline $false }
    if ($d.IsReadOnly) { Set-Disk -Number $d.Number -IsReadOnly $false }
    if ($d.PartitionStyle -eq 'RAW') { Initialize-Disk -Number $d.Number -PartitionStyle GPT; New-Partition -DiskNumber $d.Number -UseMaximumSize -DriveLetter P | Format-Volume -FileSystem NTFS -Confirm:$false | Out-Null }
    $d
}
function Etat($titre) {
    Note "--- $titre"
    foreach ($p in Get-Process disque -ErrorAction SilentlyContinue) { Note ('  programme disque.exe (pid {0}) : {1:N0} Mo de RAM occupee, dont partages entre les deux programmes' -f $p.Id, ($p.WorkingSet64 / 1MB)) }
    Note ('  programmes disque.exe actifs : ' + @(Get-Process disque -ErrorAction SilentlyContinue).Count)
    Note ('  service MSiSCSI : ' + (Get-Service MSiSCSI).Status)
    Note ('  sessions iSCSI : ' + @(Get-IscsiSession -ErrorAction SilentlyContinue).Count + ' ; portails : ' + @(Get-IscsiTargetPortal -ErrorAction SilentlyContinue).Count)
    Note ('  disque VRAMSEC present : ' + [bool](Get-Disk | Where-Object FriendlyName -like 'VRAMSEC*') + ' ; lettre P: ' + (Test-Path P:\))
    Note ('  ports ecoutes : ' + ((Get-NetTCPConnection -State Listen -ErrorAction SilentlyContinue | Where-Object LocalPort -in 3260, 3261 | ForEach-Object { '{0}:{1}' -f $_.LocalAddress, $_.LocalPort }) -join ', '))
    Note (& $outils memoire)
    $n = Pilotes | Where-Object { $_.Name -notin $script:avant }
    Note ('  pilotes charges en plus par rapport au depart : ' + $(if ($n) { ($n.Name -join ', ') } else { 'aucun' }))
}
$os = Get-CimInstance Win32_OperatingSystem
Note ('=== COMPOSANTS - GITHUB ACTIONS - {0} {1} - VRAM SIMULEE ===' -f $os.Caption, $os.Version)
$script:avant = (Pilotes).Name
Note ('Au depart : iScsiPrt = ' + (Get-CimInstance Win32_SystemDriver -Filter "Name='iScsiPrt'").State + ' ; MSiSCSI = ' + (Get-Service MSiSCSI).Status)
$d = Branche
Note '--- 1. Pilotes charges en plus une fois P: cree'
foreach ($p in Pilotes | Where-Object { $_.Name -notin $avant }) { Note ('  {0} ({1})' -f $p.Name, $p.DisplayName); Note (Signe $p.PathName) }
Note '--- 2. Pilotes qui portent le disque P:'
$pnp = Get-PnpDevice -Class DiskDrive -PresentOnly | Where-Object FriendlyName -like 'VRAMSEC*' | Select-Object -First 1
$parent = (Get-PnpDeviceProperty -InstanceId $pnp.InstanceId -KeyName DEVPKEY_Device_Parent).Data
foreach ($id in $pnp.InstanceId, $parent) {
    Note "  $id"
    foreach ($k in 'DEVPKEY_Device_DeviceDesc', 'DEVPKEY_Device_Service', 'DEVPKEY_Device_DriverProvider', 'DEVPKEY_Device_DriverInfPath', 'DEVPKEY_Device_Stack') { $x = Get-PnpDeviceProperty -InstanceId $id -KeyName $k -ErrorAction SilentlyContinue; if ($x.Data) { Note ('    {0} : {1}' -f ($k -replace 'DEVPKEY_Device_', ''), ($x.Data -join ' > ')) } }
}
Note '  pilote iSCSI et service iSCSI :'
Note (Signe "$env:SystemRoot\System32\drivers\msiscsi.sys"); Note (Signe "$env:SystemRoot\System32\iscsiexe.dll")
Note '  notre programme (pour comparaison) :'
Note ('    signature de disque.exe : ' + (Get-AuthenticodeSignature "$racine\disque.exe").Status)
Etat '3. VRAM active, sans pagefile'
Note ('  ' + (Commande 'liberer')); Start-Sleep 3
Etat '4. VRAM rendue, sans pagefile'
Note '--- 5. Tout retirer, SANS pagefile'
function Retire {
    $ok = $true
    try { Disconnect-IscsiTarget -NodeAddress $iqn -Confirm:$false; Note '  deconnexion du disque : reussie' } catch { $ok = $false; Note ('  deconnexion du disque : REFUSEE - ' + $_.Exception.Message) }
    if (-not $ok) { return $false }
    Remove-IscsiTargetPortal -TargetPortalAddress 127.0.0.1 -Confirm:$false
    Get-Process disque | Stop-Process -Force; Start-Sleep 2
    try { Stop-Service MSiSCSI -Force; Note '  service MSiSCSI : arrete' } catch { Note ('  service MSiSCSI : ' + $_.Exception.Message) }
    Remove-Item C:\vram-secours.bin -Force; Start-Sleep 2
    $true
}
$null = Retire
Etat '6. Apres le retrait'
Remove-Item "$sortie\c-*.txt"
$d = Branche; Note '--- 7. Recree, puis pagefile de 512 Mo ajoute'
Note (& $outils pagefile P:\pagefile.sys 512)
Note ('  ' + (Commande 'liberer')); Start-Sleep 3
Etat '8. VRAM rendue, AVEC pagefile'
Note '--- 9. Tout retirer, AVEC pagefile'
$null = Retire
Note ('  reglage permanent du pagefile dans le registre : ' + ((Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management').PagingFiles -join ' ; '))
Note ('  connexions iSCSI permanentes : ' + @(Get-IscsiSession | Where-Object IsPersistent).Count + ' ; demarrage du service MSiSCSI : ' + (Get-Service MSiSCSI).StartType)
Note '=== FIN ==='
