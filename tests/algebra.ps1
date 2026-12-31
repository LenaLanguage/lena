# Differential test against a separate, unoptimized reference type.
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot/.."
try {
    foreach ($case in @(
        @('u17','Characteristic: 131072','commutative ring'),
        @('mask~17','Characteristic: 2','identity = 131071'),
        @('unsigned~64','Characteristic: 18446744073709551616','@LLVM::mul'),
        @('char','not inferred','optimization: disabled'),
        @('unsigned~1','Boolean ring','Characteristic: 2')
    )) {
        $summary = & ./build/lena.exe --inspect $case[0]
        if ($LASTEXITCODE -or "$summary" -notmatch $case[1] -or "$summary" -notmatch $case[2]) {
            throw "Unexpected inspection $summary"
        }
    }
    $summary = & ./build/lena.exe examples/algebra.le --inspect bits
    if ($LASTEXITCODE -or "$summary" -notmatch 'Boolean ring') { throw 'Missing alias classification' }
    $bad = & ./build/lena.exe --inspect unsigned~65 2>&1
    if ($LASTEXITCODE -ne 1 -or "$bad" -notmatch 'unknown type') { throw 'Unknown type accepted' }
    'OK inferred properties, families and aliases'
    $source = (Get-Content examples/axioms.le -Raw).Split('main():nil')[0]
    $source += Get-Content tests/reference.le -Raw
    Set-Content build/exhaustive.le $source -Encoding utf8NoBOM
    foreach ($flag in '--explain','--no-algebra') {
        $report = & ./build/lena.exe build/exhaustive.le build/exhaustive $flag 2>&1
        if ($LASTEXITCODE) { throw "Compilation failed $report" }
        if ($flag -eq '--explain') {
            foreach ($change in '5 -> 0','4 -> 2','3 -> 2') {
                if ("$report" -notlike "*$change*") { throw "Missing $change in $report" }
            }
        }
        $result = & ./build/exhaustive.exe
        if ($LASTEXITCODE -or "$result" -ne '131072') { throw "Wrong result $result" }
        Write-Output "OK $flag across all 131072 values of u17"
    }
    # Same machine operations in both types. The second version also knows
    # a library-supplied identity for a shifted square.
    $custom = 'import console as *
        custom = type @LLVM::int(17) {
            operator +(x:self,y:self):self { return @LLVM::add(x,y) }
            operator -(x:self,y:self):self { return @LLVM::sub(x,y) }
            operator *(x:self,y:self):self { return @LLVM::mul(x,y) }
            axiom (x:self) { x + 0 == x RULE }
        }
        shifted(x:custom):custom { return x * x + 14 * x + 49 }
        main():nil { println(shifted(3)) }'
    foreach ($rule in '', 'x * x + 14 * x + 49 == (x + 7) * (x + 7)') {
        Set-Content build/custom.le ($custom.Replace('RULE',$rule)) -Encoding utf8NoBOM
        $log = & ./build/lena.exe build/custom.le build/custom --explain 2>&1
        if ($LASTEXITCODE -or (("$log" -match '4 -> 2') -ne [bool]$rule)) {
            throw "Unexpected custom rule result $log"
        }
        if ((& ./build/custom.exe) -ne '100' -or $LASTEXITCODE) { throw 'Incorrect custom square' }
    }
    $automatic = $custom.Replace('axiom (x:self) { x + 0 == x RULE }','').Replace('x * x + 14 * x + 49','x - x')
    Set-Content build/automatic.le $automatic -Encoding utf8NoBOM
    $log = & ./build/lena.exe build/automatic.le build/automatic --explain 2>&1
    if ($LASTEXITCODE -or "$log" -notmatch '1 -> 0' -or (& ./build/automatic.exe) -ne '0') {
        throw "Automatic polynomial inference failed $log"
    }
    Write-Output 'OK normalization without axiom blocks'
    Write-Output 'OK added a new optimization via Lena source only'
} finally { Pop-Location }
