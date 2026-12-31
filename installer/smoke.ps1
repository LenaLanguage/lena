param([Parameter(Mandatory)][string]$InstallDir)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
[Console]::InputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$base = (Resolve-Path $InstallDir).Path
$work = Join-Path $env:TEMP ("Lena test " + [guid]::NewGuid())
$oldPath = $env:Path
New-Item -ItemType Directory $work | Out-Null
Push-Location $work
try {
    $env:Path = "$base\bin;$env:SystemRoot\System32;$env:SystemRoot"
    & "$base/bin/lena.exe" --version
    foreach ($arg in '--check-window') {
        $test = Start-Process -FilePath "$base/LenaStart.exe" -WindowStyle Hidden -ArgumentList $arg -Wait -PassThru
        if ($test.ExitCode -ne 0) { throw "LenaStart failed $arg (code $($test.ExitCode))" }
        Write-Output "OK LenaStart $arg"
    }
    $info = & "$base/bin/lena.exe" "$base/examples/algebra.le" --inspect bits
    if ("$info" -notmatch 'Boolean ring') { throw 'Incorrect inspection' }
    Copy-Item "$base/examples/hello.le" 'лена.le'
    & "$base/bin/lena.exe" 'лена.le' 'моя программа'
    if (!(Test-Path 'моя программа.exe')) { throw 'Incorrect Unicode path' }
    foreach ($case in @(
        @('showcase','Земля · 1250.0 м · 37.5%,Луна · 384400000.0 м · нет связи,Луна · 384400000.0 м · ошибка датчика,Пакеты: 8,Флаги: 6,Канал занят на 5//6,Последний пакет: 3,Всего: 8 · Тождество: 131071'),
        @('unions','43,3.5,6.0,division by zero,missing value'),
        @('refinements','3,37.5,outside [0, 100]'),
        @('algorithms','1,-4 0 2 2 5 7 9,-4 0 2 2 5 7 9,2,7'),
        @('tree','2,0,-4,0,2,2,5,7,9'),
        @('morphisms','20.0,1300.0,3,4,-4,-3'),
        @('particles','6.25,13.0,0'),
        @('axioms','difference = 131071,square = 36,factor = 65'),
        @('expressions','u18 = 30,10 + 20 = 30'),
        @('spans','13 / 23,found,Привет!,40,30,20,40 / 7'),
        @('fractions','5//6'), @('algebra','8,6,15,1'), @('arrays','Size: 10'), @('console','Enter two numbers: Product: 42')
    )) {
        $name = $case[0]
        & "$base/bin/lena.exe" "$base/examples/$name.le" "$name app"
        $actual = ('6 7' | & "./$name app.exe") -join ','
        if ($actual -ne $case[1]) { throw "Unexpected output from $name = $actual" }
        Write-Output "OK $name $actual"
    }
    if (!(Test-Path "$base/book/index.html")) { throw 'Book missing' }
} finally {
    $env:Path = $oldPath
    Pop-Location
    Remove-Item -LiteralPath $work -Recurse -Force
}
