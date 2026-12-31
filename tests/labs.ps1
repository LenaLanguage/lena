$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot/.."
try {
    $random = [Random]::new(2026)
    $cases = [Collections.Generic.List[int[]]]::new()
    $cases.Add(@())
    $cases.Add(@(2))
    $cases.Add(@(7,2,-4,9,2,0,5))
    $cases.Add(@([int]::MinValue,0,[int]::MaxValue,-1,0))
    $cases.Add(@(-32..32))
    $cases.Add(@(32..-32))
    $cases.Add(@(2) * 128)
    foreach ($n in 2,3,7,8,15,16,31,32,63,64,127,128,255,256) {
        $cases.Add(@(1..$n | ForEach-Object { $random.Next(-25,26) }))
    }
    foreach ($lab in 'algorithms','tree') {
        $code = Get-Content "examples/$lab.le" -Raw
        $arg = if ($lab -eq 'tree') { 'values' } else { 'a' }
        $code = $code.Replace('main():nil', "trial(mut ${arg}:i32[]):nil")
        $code = $code -replace 'let (a|values):i32\[\*?\] = \{[^}]*\}', ''
        $code = $code.Replace('println(binary_search(a, 42))','println(binary_search(a, -50)) println(binary_search(a, 50))')
        $code += " main():nil { let data:i32[*] "
        $expected = [Collections.Generic.List[string]]::new()
        foreach ($a in $cases) {
            $code += "data = {" + ($a -join ',') + "} trial(mut data) "
            $sorted = $a.Clone()
            [Array]::Sort($sorted)
            if ($lab -eq 'algorithms') {
                $idx = [Array]::IndexOf($a,2)
                $expected.Add($(if ($idx -lt 0) { $a.Length } else { $idx }))
                $expected.Add(($sorted -join ' '))
                $expected.Add(($sorted -join ' '))
                foreach ($key in 2,-50,50) {
                    $idx = [Array]::IndexOf($sorted,$key)
                    $expected.Add($(if ($idx -lt 0) { $a.Length } else { $idx }))
                }
            } else {
                $expected.Add(@($a | Where-Object { $_ -eq 2 }).Count)
                $expected.Add('0')
                foreach ($key in $sorted) { $expected.Add($key) }
            }
        }
        Set-Content "build/lab-$lab.le" ($code + '}') -Encoding utf8NoBOM
        & ./build/lena.exe "build/lab-$lab.le" "build/lab-$lab"
        if ($LASTEXITCODE) { throw "Compilation failed for $lab" }
        $actual = @(& "./build/lab-$lab.exe")
        if ($LASTEXITCODE -or $actual.Count -ne $expected.Count) { throw "$lab failed, lines $($actual.Count) expected $($expected.Count)" }
        for ($i=0; $i -lt $actual.Count; $i++) {
            if ($actual[$i] -cne $expected[$i]) { throw "$lab line $i got $($actual[$i]) expected $($expected[$i])" }
        }
        "OK $lab on $($cases.Count) arrays, $($actual.Count) output lines"
    }
} finally { Pop-Location }
