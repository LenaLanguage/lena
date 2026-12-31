#requires -Version 7.3
param([string]$Compiler = "$PSScriptRoot/../build/lena.exe")
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$compilerPath = (Resolve-Path $Compiler).Path
$dir = New-Item -ItemType Directory -Force "$PSScriptRoot/../build/unicode-test"
Push-Location $dir
try {
    $text = ('x' * 511) + 'Леночка! Привет 🌍'
    'import console as * main():nil { println("' + $text + '") }' | Set-Content check-text.le -Encoding utf8NoBOM
    & $compilerPath check-text.le check-text
    $run = Start-Process ./check-text.exe -RedirectStandardOutput bytes.txt -WindowStyle Hidden -Wait -PassThru
    $raw = [IO.File]::ReadAllBytes("$dir\bytes.txt")
    $expected = [Text.Encoding]::UTF8.GetBytes($text + [Environment]::NewLine)
    if ($run.ExitCode -or [Convert]::ToHexString($raw) -ne [Convert]::ToHexString($expected)) {
        throw 'Redirected output differs from UTF-8'
    }
    'main():nil { let values:u32[] = {10, 20, "30"} }' | Set-Content лена.le -Encoding utf8NoBOM
    $failed = Start-Process $compilerPath -ArgumentList 'лена.le out.o --color=never' -RedirectStandardError errors.txt -WindowStyle Hidden -Wait -PassThru
    $message = [Text.UTF8Encoding]::new($false,$true).GetString([IO.File]::ReadAllBytes("$dir\errors.txt"))
    if ($failed.ExitCode -ne 1 -or $message -notmatch 'лена.le:1:' -or
        $message -notmatch 'expected u32, got a string literal' -or $message -notmatch 'remove the quotes: 30') {
        throw "Unexpected UTF-8 diagnostic $message"
    }
    & $compilerPath check-text.le 'пример тест'
    if (!(Test-Path 'пример тест.exe')) { throw 'Incorrect Unicode executable path' }
    clang -municode -std=c11 "$PSScriptRoot/console-output.c" -o probe.exe
    $probe = Start-Process ./probe.exe -ArgumentList ('"' + $compilerPath + '"') -WindowStyle Hidden -Wait -PassThru
    if ($probe.ExitCode) { throw "Console probe failed with code $($probe.ExitCode)" }
    'OK CP866 console, Unicode paths, diagnostics, split multibyte character, UTF-8 file'
} finally { Pop-Location }
