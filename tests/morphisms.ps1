$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot/.."
try {
    function Test-MorphismReport($source, $type, $header, $result, $law) {
        $lines = @(& ./build/lena.exe "examples/$source.le" --inspect $type)
        $i = [Array]::IndexOf($lines,$header)
        if ($LASTEXITCODE -or $i -lt 0 -or !$lines[$i+1].Contains($result) -or !$lines[$i+2].Contains($law)) {
            throw "Unexpected report for $header $lines"
        }
        "OK $header"
    }
    Test-MorphismReport properties i32 'Built-in: i32 -> f64' 'injective: yes, surjective: no' 'homomorphism (+,*): no'
    Test-MorphismReport properties i32 'Built-in: i32 -> f32' 'injective: no, surjective: no' 'homomorphism (+,*): no'
    Test-MorphismReport properties f64 'Built-in: f64 -> i32' 'total: no, injective: no, surjective: yes' 'homomorphism (+,*): n/a'
    Test-MorphismReport properties f32 'Built-in: f32 -> i32' 'total: no, injective: no, surjective: no' 'homomorphism (+,*): n/a'
    Test-MorphismReport properties f64 'Built-in: f64 -> f32' 'injective: no, surjective: yes' 'homomorphism (+,*): no'
    Test-MorphismReport properties f32 'Built-in: f32 -> f64' 'injective: yes, surjective: no' 'homomorphism (+,*): no'
    Test-MorphismReport properties u17 'Morphism: u17 -> u8 via project(x)' 'injective: no, surjective: yes' 'homomorphism (+,*): yes'
    Test-MorphismReport properties u17 'Morphism: u8 -> u17 via extend(x)' 'injective: yes, surjective: no' 'homomorphism (+,*): no'
    Test-MorphismReport properties f64 'Morphism: f64 -> f64 via identity(x)' 'bijective: yes' 'isomorphism (+,*): yes'
    Test-MorphismReport properties f64 'Morphism: f64 -> f64 via square(x)' 'injective: no, surjective: no' 'homomorphism (+,*): no'
    Test-MorphismReport properties f64 'Morphism: f64 -> f64 via polynomial(x)' 'injective: unknown' 'isomorphism (+,*): unknown'
    Test-MorphismReport morphisms i32 'Morphism: f64 -> i32 via trunc_i32(x)' 'total: no, injective: no, surjective: yes' 'homomorphism (+,*): n/a'
    Test-MorphismReport morphisms kilometer 'Morphism: kilometer -> meter via meter(x)' 'injective: no, surjective: no' 'homomorphism (+,*): no'
    # Execute the overflow witness independently of the inspection pass.
    $program = (Get-Content examples/morphisms.le -Raw).Split('main():nil')[0] + @'
main():nil {
    let a:kilometer = 1.7976931348623157e308
    let b:kilometer = 1.7976931348623155e308
    if (a != b and a < kilometer::INFINITY and b < kilometer::INFINITY and meter(a) == meter(b) and meter(a) == meter::INFINITY) {
        println("collision")
    }
}
'@
    Set-Content build/overflow.le $program -Encoding utf8NoBOM
    & ./build/lena.exe build/overflow.le build/overflow
    if ($LASTEXITCODE -or (& ./build/overflow.exe) -ne 'collision') { throw 'Invalid overflow witness' }
    'OK distinct finite inputs both map to infinity'
} finally { Pop-Location }
