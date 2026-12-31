#requires -Version 7.3
param([version]$Version = '2.0.8', [string]$WixDir, [string]$WorkDir, [string]$OutputDir)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = Split-Path $PSScriptRoot
$pack = if ($WorkDir) { [IO.Path]::GetFullPath($WorkDir,$PWD.Path) } else { Join-Path $root 'build/pack' }
$dist = if ($OutputDir) { [IO.Path]::GetFullPath($OutputDir,$PWD.Path) } else { Join-Path $root dist }
$stage = Join-Path $pack ("stage-" + [guid]::NewGuid())
$mingw = Split-Path (Split-Path (Get-Command llvm-config.exe).Source)
if (!$WixDir) { $WixDir = Join-Path $pack wix }
New-Item -ItemType Directory -Force $pack,$dist,"$stage/bin","$stage/lib","$stage/licenses" | Out-Null
if (!(Test-Path "$WixDir/candle.exe")) {
    $zip = "$pack/wix.zip"
    Invoke-WebRequest https://github.com/wixtoolset/wix3/releases/download/wix3141rtm/wix314-binaries.zip -OutFile $zip
    if ((Get-FileHash $zip).Hash -ne '6AC824E1642D6F7277D0ED7EA09411A508F6116BA6FAE0AA5F2C7DAA2FF43D31') {
        throw 'WiX archive checksum mismatch'
    }
    Expand-Archive $zip $WixDir -Force
}
$WixDir = (Resolve-Path $WixDir).Path
Push-Location $pack
try {
    cmake -S $root -B compiler -G Ninja -DCMAKE_C_COMPILER=clang -DLENA_BUNDLED=ON "-DLENA_VERSION=$Version" -DCMAKE_BUILD_TYPE=Release
    cmake --build compiler
    mdbook build "$root/book"
    Copy-Item compiler/lena.exe "$stage/bin"
    Copy-Item "$mingw/bin/ld.exe" "$stage/bin/lena-ld.exe"
    Copy-Item "$mingw/lib/libkernel32.a" "$stage/lib"
    Copy-Item "$root/std","$root/examples","$root/build/book" $stage -Recurse
    Copy-Item "$root/license" "$stage/licenses/Lena.txt"
    foreach ($pkg in 'llvm-libs','binutils','crt','libgcc','gcc','libffi','libwinpthread','gettext-runtime','libiconv','libxml2','zlib','zstd') {
        Copy-Item "$mingw/share/licenses/$pkg" "$stage/licenses/$pkg" -Recurse
    }
    # Walk the imports, using only the selected MinGW installation.
    $queue = [Collections.Generic.Queue[string]]::new()
    Get-ChildItem "$stage/bin" | ForEach-Object { $queue.Enqueue($_.FullName) }
    while ($queue.Count) {
        $file = $queue.Dequeue()
        foreach ($line in (llvm-readobj --coff-imports $file)) {
            if ($line -notmatch '^\s*Name: ([\w.+-]+\.dll)$') { continue }
            $dll = $Matches[1]
            if (Test-Path "$stage/bin/$dll") { continue }
            if (Test-Path "$mingw/bin/$dll") {
                Copy-Item "$mingw/bin/$dll" "$stage/bin"
                $queue.Enqueue("$stage/bin/$dll")
            } elseif (!(Test-Path "$env:SystemRoot/System32/$dll")) { throw "Missing $dll" }
        }
    }

    & "$PSScriptRoot/branding.ps1" "$root/.github/img/lena-2025.png"
    windres -I "$PSScriptRoot" -I "$pack" -i "$PSScriptRoot/launcher.rc" -o launcher.o
    clang -std=c11 -O2 -Wall -Wextra -municode -mwindows "-DLENA_BUILD=L`"$Version`"" "$PSScriptRoot/launcher.c" launcher.o -o "$stage/LenaStart.exe" -lshell32 -lgdi32 -lole32
    & "$PSScriptRoot/smoke.ps1" $stage

    # Stable MSI component identities across releases, independent of the build path.
    $refs = [Collections.Generic.List[string]]::new()
    function Write-LenaDirectory([string]$dir) {
        foreach ($item in (Get-ChildItem $dir)) {
            $rel = [IO.Path]::GetRelativePath($stage,$item.FullName)
            $bytes = [Text.Encoding]::UTF8.GetBytes('LenaLanguage/2/' + $rel.ToLowerInvariant())
            $id = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).Substring(0,32)
            $guid = [guid]::Parse($id)
            $name = [Security.SecurityElement]::Escape($item.Name)
            if ($item.PSIsContainer) {
                "<Directory Id='D$id' Name='$name'>"
                Write-LenaDirectory $item.FullName
                '</Directory>'
            } else {
                $source = [Security.SecurityElement]::Escape($item.FullName)
                "<Component Id='C$id' Guid='$guid' Win64='yes'>"
                $fileId = if ($rel -eq 'LenaStart.exe') { 'LenaStartFile' } else { "F$id" }
                "<File Id='$fileId' Name='$name' Source='$source'/>"
                "<RegistryValue Root='HKCU' Key='Software\LenaLanguage\Lena2\Files' Name='$id' Type='integer' Value='1' KeyPath='yes'/>"
                "<RemoveFolder Id='R$id' On='uninstall'/>"
                '</Component>'
                $refs.Add("<ComponentRef Id='C$id'/>")
            }
        }
    }
    $begin = '<Include xmlns="http://schemas.microsoft.com/wix/2006/wi">'
    @($begin; Write-LenaDirectory $stage; '</Include>') | Set-Content payload.wxi
    @($begin; $refs; '</Include>') | Set-Content refs.wxi
    $msi = "$dist/Lena-$Version-preview-x64.msi"
    & "$WixDir/candle.exe" -nologo -arch x64 "-dVersion=$Version" "-I$pack" "$PSScriptRoot/Lena.wxs"
    & "$WixDir/light.exe" -nologo -sice:ICE91 -ext WixUIExtension -cultures:ru-ru -out $msi -spdb Lena.wixobj
    $hash = (Get-FileHash $msi).Hash.ToLowerInvariant()
    "$hash  $(Split-Path $msi -Leaf)" | Set-Content "$msi.sha256" -Encoding ascii
    Write-Output $msi
} finally {
    Pop-Location
    if ((Split-Path $stage) -eq $pack -and (Split-Path $stage -Leaf) -match '^stage-[a-f0-9-]{36}$') {
        Remove-Item -LiteralPath $stage -Recurse -Force
    }
}
