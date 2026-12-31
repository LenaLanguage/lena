$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot/.."
try {
    function Test-LenaProgram($source, $expected, $library = @(), $stdinText = $null) {
        Set-Content build/test.le $source -Encoding utf8NoBOM
        & ./build/lena.exe build/test.le build/test.o @library
        if ($LASTEXITCODE) { throw "Compilation failed" }
        & ld -e lena_start --subsystem console build/test.o -lkernel32 -o build/test.exe
        if ($LASTEXITCODE) { throw "Link failed" }
        $imports = & llvm-readobj --coff-imports build/test.exe
        $dlls = $imports | Where-Object { $_ -match '^\s*Name:' }
        if ($LASTEXITCODE -or "$dlls".Trim() -ne 'Name: KERNEL32.dll') {
            throw "Unexpected imports $dlls"
        }
        $lines = if ($null -eq $stdinText) { & ./build/test.exe } else { $stdinText | & ./build/test.exe }
        $actual = $lines -join ','
        if ($LASTEXITCODE -or $actual -ne $expected) { throw "Expected $expected, got $actual" }
        Write-Output "OK $actual"
    }
    function Test-LenaError($body, $reason) {
        Set-Content build/test.le "import console as * main():nil { $body }" -Encoding ascii
        $log = & ./build/lena.exe build/test.le build/test.o std/core/prelude.le 2>&1
        if (!$LASTEXITCODE -or "$log" -notmatch $reason) { throw "Expected $reason, got $log" }
        Write-Output "OK $reason"
    }
    function Test-RejectedSource($source, $reason, $lib = 'std/core/prelude.le') {
        Set-Content build/test.le $source -Encoding utf8NoBOM
        $log = & ./build/lena.exe build/test.le build/test.o $lib 2>&1
        if ($LASTEXITCODE -ne 1 -or "$log" -notmatch $reason) { throw "Expected $reason, got $log" }
        Write-Output "OK $reason"
    }
    Test-LenaProgram (Get-Content examples/unions.le -Raw) '43,3.5,6.0,division by zero,missing value'
    Test-LenaProgram (Get-Content examples/refinements.le -Raw) '3,37.5,outside [0, 100]'
    Test-LenaProgram 'import console as * number = i32 | f64 mixed = f64 | i32 | i32
        show(x:mixed):nil { if (x in i32) { println(x + 1) } else { println(x + 1.5) } }
        main():nil { let xs:number[] = {41, 2.5} show(xs[0]) show(xs[1]) }' '42,4.0'
    Test-LenaProgram 'import console as * optional~T = T | nil maybe = optional~i32
        box = struct { value:optional~i32 }
        get(x:maybe):i32 { match(x) { nil => return 0, i32(n) => return n } }
        main():nil { let b:box println(get(b.value)) b.value = 7 println(get(b.value))
        let a:i32?[*] = {9,nil} a.resize(3) println(get(a[0])) println(get(a[2])) }' '0,7,9,0'
    Test-LenaProgram 'import console as * E = enum { bad } D = enum { missing }
        err = E | D result~T = T | err
        step(a:i32):i32 | E { if (a == 0) {return E::bad} return a }
        run(x:i32):D | E | i32 { let tmp:i32[*] = {1,2} let n = step(x)? return n + 1 }
        check(r:result~i32):nil { if (r in err) { println(0) } else { println(r) } }
        main():nil { check(run(0)) check(run(6)) }' '0,7'
    Test-LenaProgram 'import console as * P = {x:i32 | x > 0}
        f(x:i32):P? { if (x in P) {return P(x)} else {return nil} }
        main():nil { let x = f(6) if (x != nil) {println(x)} let y = f(-1)
        if (y == nil) { println(0) } }' '6,0'
    Test-LenaProgram 'import console as * pct = {x:f64 | x >= 0.0 and x <= 100.0}
        main():nil {let p:pct let q:pct = 100.0 println(p) println(q)
        if (f64::NAN in pct) {println(1)} else {println(0)} }' '0.0,100.0,0'
    Test-RejectedSource 'main():nil {let x:i32 | f64 = true}' 'not a variant'
    Test-RejectedSource 'main():nil {let x:i32? let a:i32 = x}' 'type mismatch'
    Test-RejectedSource 'main():nil {let x:i32? let a = x + 1}' 'operator not defined'
    Test-RejectedSource 'main():nil {let x:i32? match(x) {nil => {}}}' 'non-exhaustive match'
    Test-RejectedSource 'main():nil {let x:i32? match(x) {nil => {} nil => {}}}' 'duplicate match arm'
    Test-RejectedSource 'main():nil {let x:i32? if (x in f64) {}}' 'not a variant'
    Test-RejectedSource 'main():nil {let x:i32? let y = x?}' 'union return type'
    Test-RejectedSource 'E = enum {bad} f(x:i32?):i32 | E {return x?} main():nil {}' 'not a variant'
    Test-RejectedSource 'f(x:i32 | f64):i32? {return x?} main():nil {}' 'ambiguous success'
    Test-RejectedSource 'P = {x:i32 | x > 0} main():nil { let n:P = 0 }' 'violates refinement P'
    Test-RejectedSource 'P = {x:i32 | x > 0} main():nil { let n:P }' 'missing initializer'
    Test-RejectedSource 'P = {x:f64 | x >= 0.0 and x <= 100.0} main():nil {let x:P = 100.01}' 'violates refinement P'
    Test-RejectedSource 'P = {x:f64 | x >= 0.0 and x <= 100.0} main():nil {let x = P(f64::NAN)}' 'violates refinement P'
    Test-RejectedSource 'P = {x:i32 | x > 0} main():nil {let x:i32 = 1 let p:P = x}' 'type mismatch'
    Test-LenaProgram (Get-Content examples/morphisms.le -Raw) '20.0,1300.0,3,4,-4,-3'
    Test-LenaProgram 'import console as * A = type f64 { const DEFAULT:self = 2.5 const RATE:self = 3.0 }
        B = type A { const RATE:self = 4.0 }
        main():nil { let b:B println(b * B::RATE) println(A::RATE) println(f64::DEFAULT) println(B::NAN) }' '10.0,3.0,0.0,nan'
    Test-LenaProgram 'import console as * index = type i32 { const DEFAULT:self = -4 }
        step = type u17 { const LIMIT:self = 131071 }
        main():nil { let a:index[*] = {index::DEFAULT} a.resize(2) println(a[1]) println(step::LIMIT + 1) }' '-4,0'
    Test-LenaProgram 'import console as * import rounding as r main():nil {
        println(r::nearest_i32(-2.5)) println(r::ceil_i32(-2147483648.5))
        println(r::trunc_i32(2147483647.9)) println(r::floor_i32(1.9))
        let n:i32 = -7 println(f32(n)) println(f64(n))
    }' '-3,-2147483648,2147483647,1,-7.0,-7.0'
    Test-RejectedSource 'A = type f64 {} main():nil { let a:A let x:f64 = a }' 'type mismatch'
    Test-RejectedSource 'A = type f64 {} B = type f64 {} main():nil { let a:A let b:B let c = a + b }' 'type mismatch'
    Test-RejectedSource 'A = type f64 {} B = type f64 {} main():nil { let a:A let b = B(a) }' 'no direct morphism'
    Test-RejectedSource 'A = type f64 {} B = type f64 {} morphism A -> B(x) { return B(f64(x)) }
        main():nil { let a:A let b:B = a }' 'type mismatch'
    Test-RejectedSource 'A = type f64 {} B = type f64 {} morphism A -> B(x) { return B(f64(x)) }
        morphism A -> B(x) { return B(f64(x)) } main():nil {}' 'duplicate morphism'
    Test-RejectedSource 'A = type u8 { const LIMIT:self = 256 } main():nil {}' 'constant out of range'
    Test-RejectedSource 'A = type f64 { const DEFAULT:self = 1.0 const DEFAULT:self = 2.0 } main():nil {}' 'duplicate DEFAULT'
    Test-RejectedSource 'morphism bad(x:f64,y:f64):i32 { return 0 } main():nil {}' 'named morphism'
    Test-LenaProgram 'import console as * main():nil {
        println(f32::INFINITY) println(-f64::INFINITY) println(f32::NAN)
        let x = f64::NAN
        if (x != x and not (x == x)) { println(x) }
        if (f32::INFINITY > f32::DEFAULT) { println(1) }
    }' 'inf,-inf,nan,nan,1'
    Test-RejectedSource 'main():nil { let x:f32 = f64::NAN }' 'type mismatch'
    Test-RejectedSource 'X = type @LLVM::float(32) {} main():nil { let x = X::NAN }' 'unknown real constant'
    Test-RejectedSource 'X = type @LLVM::float(32) { const N:self = @LLVM::nan() const N:self = @LLVM::infinity() } main():nil {}' 'duplicate real constant'
    Test-LenaProgram 'import console as * voltage = type @LLVM::float(64) {
        const DEFAULT:self = -0.75
        operator +(a:self,b:self):self { return @LLVM::fadd(a,b) }
    } main():nil { let v:voltage println(f64(v + 1.25)) }' '0.5'
    Test-LenaProgram (Get-Content examples/particles.le -Raw) '6.25,13.0,0'
    Test-LenaProgram 'import console as * main():nil {
        let x:f32 = -1.25 println(x) println(1.0 / 3.0) println(1.2e-8)
        println(i32(f64(x) * 4.0)) println(0.0 / 0.0) println(1.0 / 0.0)
    }' '-1.25,0.333333,1.2e-8,-5,nan,inf'
    Test-LenaProgram 'import console as * C = enum { red = 4, blue }
        P = struct { x:f64, c:C } main():nil { let p:P p.x = 0.25
        if (p.c != C::blue) { println(p.x) println(u32(p.c)) } }' '0.25,4'
    Test-RejectedSource 'X = type @LLVM::struct(@LLVM::ptr(0)) {} main():nil {}' 'pointer types'
    Test-RejectedSource 'X = real~17 main():nil {}' 'float width'
    Test-RejectedSource 'X = type @LLVM::float(32) { operator +(a:self,b:self):self { return @LLVM::add(a,b) } } main():nil {}' 'incompatible'
    Test-RejectedSource 'main():nil { let x:f32 = 1.0 let y:f64 = x }' 'type mismatch'
    Test-RejectedSource 'C = enum(u8) { a = 255, b } main():nil {}' 'enum value out of range'
    Test-RejectedSource 'C = enum { a, b = 0 } main():nil {}' 'duplicate enum value'
    Test-RejectedSource 'C = enum { a } main():nil { let c:C = 0 }' 'named enum'
    Test-RejectedSource 'C = enum { a } main():nil { let c = C::b }' 'unknown enum variant'
    Test-RejectedSource 'C = enum { a } D = enum { a } main():nil { let c:C = D::a }' 'type mismatch'
    Test-RejectedSource 'P = struct { x:i32, x:f64 } main():nil {}' 'duplicate field'
    Test-LenaProgram (Get-Content examples/expressions.le -Raw) 'u18 = 30,10 + 20 = 30'
    Test-LenaProgram (Get-Content examples/spans.le -Raw) '13 / 23,found,Привет!,40,30,20,40 / 7'
    Test-LenaProgram 'import console as * import text as *
        main():nil {
            let a = "🌍Л", b = ""
            println(a.length()) println(a.bytes())
            println(a.contains("")) println(b.contains("x")) println(b.equal(""))
            let x = -3
            if (not false and (x + 1) < 0 or false) { println("@{x * x}") }
        }' '2,6,1,0,1,9'
    Test-LenaProgram 'import console as * import buffer as * main():nil {
        let bytes:u8[*] = "hello"
        let s:u8[] = bytes[1...4]
        write(s)
        let empty = s[3...3]
        write(empty)
        println(empty.size())
    }' 'ell0'
    Test-LenaError 'let x:i32[*] = {1,2} let part = x[0...1] x.resize(3)' 'conflicting array borrow'
    Test-LenaError 'let x:i32[] = {1,2} let part = x[0..1] part[0] = 3' 'cannot modify const'
    Test-LenaError 'println("@{2 + }")' 'expected name'
    Test-LenaError 'let x = 2147483648' 'literal out of range'
    Test-RejectedSource 'import console as cs overload println(x:u8):nil {} main():nil {}' 'unknown overload target'
    Test-LenaProgram (Get-Content examples/axioms.le -Raw) 'difference = 131071,square = 36,factor = 65'
    $tiny = 'small = type @LLVM::int(8) {
        operator +(x:self,y:self):self { return @LLVM::add(x,y) }
        operator -(x:self,y:self):self { return @LLVM::sub(x,y) }
        operator *(x:self,y:self):self { return @LLVM::mul(x,y) }
        axiom (x:self) { x + x == x * 2 }
    }'
    Test-RejectedSource "$($tiny.Replace('x * 2','x * 3')) main():nil {}" 'false axiom'
    Test-RejectedSource "$($tiny.Replace('::add','::xor')) main():nil {}" 'require unsigned LLVM'
    Test-RejectedSource "$($tiny.Replace('x * 2','y * 2')) main():nil {}" 'unbound axiom'
    Test-LenaProgram "import console as * $tiny main():nil { let x:small = 255 println(x * x - x * x) }" '0'
    Test-LenaProgram 'import console as * next():u17 { print("!") return 2 }
        main():nil { println(next() - next()) }' '!!0'
    Test-LenaProgram 'import console as * bit = unsigned~1
        main():nil {
            let a:bit = 1
            let b:u64 = 18446744073709551615
            println((a + 1) * (a - 1) - a * a)
            println((b + 1) * (b - 1) - b * b)
        }' '1,18446744073709551615'
    foreach ($case in 'let a:i32[] = {1,2} let s = a[2...1]',
                      'let a:i32[] = {1,2} let s = a[0..2]',
                      'let a:i32[] = {1,2} let s = a[-1...1]',
                      'let t = @LLVM::insert("a",9,1) let b = t.data()') {
        Set-Content build/test.le "import console as * main():nil { $case }" -Encoding utf8NoBOM
        & ./build/lena.exe build/test.le build/test.exe
        if ($LASTEXITCODE) { throw "Compilation failed $case" }
        & ./build/test.exe
        if ($LASTEXITCODE -ne 2) { throw "Missing guard $case" }
        Write-Output "OK guarded $case"
    }
    $core = @('std/core/prelude.le')
    Test-LenaProgram (Get-Content examples/aliases.le -Raw) '30'
    Test-LenaProgram 'import console as cs import rational as r
        println(a:i32):nil { cs::println("local @{a}") }
        main():nil {
            let pair:(u8,i32) = cs::input("pair: ")
            println(pair.1)
            let x:r::rational = 1//2
            cs::println(x)
            let message:cs::str = "Hi!"
            cs::println(message)
        }' 'pair: local -2,1//2,Hi!' $core '1 -2'
    Test-LenaProgram 'import console as a import console as b import console as *
        main():nil { a::print("a") b::print("b") println("c") }' 'abc'
    Test-LenaProgram 'import console as cs
        unsigned~N = type @LLVM::int(N) {
            operator +(a:self,b:self):self { return @LLVM::add(a,b) }
        }
        u18 = unsigned~18
        plus(a:u18,b:u18):u18 { return a + b }
        main():nil { let a:u18 = 10, b:u18 = 20 cs::println(plus(a,b)) }' '30' @('--no-prelude')
    Test-RejectedSource 'import console as cs main():nil { println(5) }' 'unknown procedure'
    Test-RejectedSource 'import console as cs import range as cs main():nil {}' 'duplicate import alias'
    Test-RejectedSource 'import console as cs main():nil { foo::println(1) }' 'unknown import alias'
    Test-RejectedSource 'import console as cs main():nil { let a:cs::i32 = 1 }' 'unknown type'
    Test-RejectedSource 'import console as cs overload println() main():nil {}' 'overload expects'
    Test-RejectedSource 'import console as cs u18 = unsigned~18
        plus(a:u18,b:u18):u18 { return a + b }
        main():nil { let a:i32 = 10, b:i32 = 20 cs::println(plus(a,b)) }' 'expected u18, got i32'
    $version = & ./build/lena.exe --version
    if ($LASTEXITCODE -or $version -notmatch '^Lena 2') { throw 'Missing version' }
    Write-Output "OK $version"
    foreach ($case in @(
        @{ source = 'algebra'; output = 'build/cli algebra'; expected = '8,6,15,1' }
        @{ source = 'arrays'; output = 'build/cli-array.exe'; expected = 'Size: 10' }
    )) {
        & ./build/lena.exe "examples/$($case.source).le" $case.output
        if ($LASTEXITCODE) { throw "Could not link $($case.source)" }
        $exe = [IO.Path]::ChangeExtension($case.output, 'exe')
        $actual = (& $exe) -join ','
        if ($LASTEXITCODE -or $actual -ne $case.expected) { throw "Unexpected CLI result $actual" }
        Write-Output "OK CLI $actual"
    }
    Test-LenaProgram (Get-Content examples/ranges.le -Raw) 'inside,present,expanded,0,1' $core
    Test-LenaProgram 'import console as * import range as * main():nil {
        let x:i32 = -1
        println(x on -3...0)
        println(x in .-2..0)
        println(x in .2...2)
        println(x on 5..0)
    }' '1,1,0,0' $core
    Test-LenaProgram (Get-Content examples/tuples.le -Raw) 'sum = 13, product = 42,42,Лена,7' $core
    Test-LenaProgram (Get-Content examples/console.le -Raw) 'Enter two numbers: Product: 42' $core '6 7'
    Test-LenaProgram 'import console as * main():nil {
        let (x:i32, y:u8, z:u64) = input()
        println(x)
        println(y)
        println(z)
    }' '-2147483648,255,18446744073709551615' $core "-2147483648`n+255 18446744073709551615"
    foreach ($bad in '1 2','1 256 3','1 -1 3','2147483648 1 2','1 2 18446744073709551616','1x 2 3') {
        $bad | & ./build/test.exe
        if ($LASTEXITCODE -ne 2) { throw "Expected input failure for $bad" }
        Write-Output "OK rejected $bad"
    }
    Test-LenaError 'let x = input()' 'needs a target'
    Test-LenaError 'let pair = (1, 2) println(pair.2)' 'tuple index out of bounds'
    Test-LenaError 'let (x, y) = (1, 2, 3)' 'tuple arity mismatch'
    Test-LenaError 'let a:i32 a, a = 1, 2' 'duplicate tuple target'
    Test-LenaError 'let p:(i32, u8) = (1, 256)' 'out of range'
    Test-LenaProgram 'import console as *
        first(p:(i32, u8)):i32 { return p.0 }
        main():nil {
            let p:(i32, u8) = input()
            println(first(p))
            println(p.1)
            let n:i32 = input()
            println(n)
        }' '8,9,-10' $core '8 9 -10'
    Test-LenaProgram (Get-Content examples/control.le -Raw) 'Ровно 90,0' @('std/core/prelude.le')
    Test-LenaProgram 'import console as * main():nil {
        let a:i32[*] = {-2,0,3}
        let b:i32[*]
        let n:i32
        for (x = b) { n = n + 100 }
        for (x = a) { if (x < 0) { n = n + 1 } else if (x >= 3) { n = n + 2 } }
        for (x = a by 18446744073709551615) { n = n + x }
        while (n <= 0) { n = n + 10 }
        println(n)
        do { n = n + 1 } while (n < 0)
        println(n)
    }' '1,2' @('std/core/prelude.le')
    foreach ($bad in 'if x > 0 {}', 'while x != 0 {}', 'do {} while x == 0',
        'if (x > 0) {} else if x != 1 {}', 'for i = a by 1 {}') {
        Test-LenaError "let x:u8 let a:u8[2] $bad" "expected '\('"
    }
    Test-LenaError 'let x:u8 if (x > 0 {}' "expected '\)'"
    Test-LenaError 'let a:u8[2] for (x = a by 0) {}' 'positive'
    Test-LenaError 'let a:u8[*] for (x = a) { a.resize(0) }' 'conflicting'
    Test-LenaError 'let a:u8[2] for (x = a) {} println(x)' 'unknown local'
    $rule = Get-Content std/rational.le -Raw
    foreach ($bad in $rule.Replace('if (d == 0)', 'if d == 0'), $rule.Replace('while (b != 0)', 'while b != 0')) {
        Test-RejectedSource "$bad main():nil {}" "expected '\('"
    }
    Test-LenaProgram (Get-Content examples/arrays.le -Raw) 'Size: 10' @('std/core/prelude.le')
    Test-LenaProgram (Get-Content examples/ownership.le -Raw) '13,5,108,6' @('std/core/prelude.le')
    $lib = @('std/core/prelude.le')
    Test-LenaProgram 'import console as *
        first~T(const a:T[]):T { return a[0] }
        set(mut a:u17[], n:u17):nil { a[0] = n }
        take(yield a:u17[*]):u17 { return a[0] }
        main():nil {
            let a:u17[] = {2,3,4}
            set(mut a, 131071)
            let b = a.copy()
            set(mut b, 5)
            println(first~u17(a))
            println(take(yield b))
            b = {42}
            b.resize(3)
            println(b[0]) println(b[2])
            b.resize(0)
            println(b.size())
            b = {99}
            println(b[0])
        }' '131071,5,42,0,0,99' $lib
    Test-LenaProgram 'import console as *
        main():nil {
            let a:i32[][*] = {{1,2,3},{4,5,6}}
            a.resize(3)
            a[2][1] = -99
            println(a.size()) println(a[0].size()) println(a[1][2])
            println(a[2][0]) println(a[2][1])
            let b:i32[*][] = {{1},{2,3}}
            b[0].resize(4)
            b[0][3] = 77
            println(b[0].size()) println(b[0][3]) println(b[1][1])
            let t:char[*] = "Л🌙"
            println(t.size()) putchar(t[1])
        }' '3,3,6,0,-99,4,77,3,2,🌙' $lib
    Test-LenaProgram 'import console as *
        item = type @LLVM::int(16) { const DEFAULT:self = 12 }
        main():nil {
            let a:item[*]
            let i:usize
            do {
                a.resize(12)
                a[6] = 1
                a.resize(2)
                i = i + 1
            } while (i != 5000)
            a.resize(7)
            println(a[6])
        }' '12' $lib
    Test-LenaProgram 'import console as *
        swallow(yield a:u32[*]):nil { let b = yield a println(b.size()) }
        pair(const a:u32[], const b:u32[]):nil { println(a[0] + b[0]) }
        main():nil {
            let a:u32[*] = {19}
            pair(a,a)
            let c:u32[*] = {0,0}
            c = yield a
            swallow(yield c)
            a = {1,2}
            println(a.size())
        }' '38,1,2' $lib
    Test-LenaProgram 'import console as *
        fill(mut a:i32[]):nil { a[0] = 77 }
        expand(mut a:i32[*]):nil { a.resize(8) }
        size(const a:i32[]):usize { return a.size() }
        main():nil {
            let r:i32[*][2]
            expand(mut r[1])
            fill(mut r[1])
            let table:i32[3][2]
            fill(mut table[0])
            println(size(r[1])) println(r[1][0]) println(table[0][0]) println(table[1][0])
        }' '8,77,77,0' $lib
    foreach ($body in 'let a:u8[*] a[0] = 0',
        'let a:u32[*] a.resize(18446744073709551615)',
        'let a:u8[*] let n:i32 = -1 a.resize(n)',
        'let a:u8[*] = {1,2} a.resize(1) a[1] = 0') {
        Set-Content build/test.le "main():nil { $body }" -Encoding ascii
        & ./build/lena.exe build/test.le build/test.o std/core/prelude.le
        if ($LASTEXITCODE) { throw "Compilation failed: $body" }
        & ld -e lena_start --subsystem console build/test.o -lkernel32 -o build/test.exe
        if ($LASTEXITCODE) { throw "Link failed" }
        & ./build/test.exe
        if ($LASTEXITCODE -ne 2) { throw "Missing runtime guard: $body" }
        Write-Output "OK guarded $body"
    }
    Test-LenaError 'let a:u8[*] let b = a' 'copy'
    Test-LenaError 'let a:u8[*] let b = yield a println(a.size())' 'use after yield'
    Test-LenaError 'let a:u8[*] let b = yield a let c = yield a' 'use after yield'
    Test-LenaError 'let a:u8[2] a.resize(3)' 'cannot resize'
    Test-LenaError 'let a:u8[2] let b = yield a' 'owned dynamic'
    Test-LenaError 'let a:u8[*] if (a.size() > 0) { let b = yield a }' 'outside control flow'
    Test-LenaError 'let a:u8[][*] = {{1,2},{3}}' 'row width'
    Test-RejectedSource 'f(const a:u8[]):nil { a[0] = 1 } main():nil {}' 'const array'
    Test-RejectedSource 'f(mut a:u8[]):nil { a.resize(3) } main():nil {}' 'cannot resize'
    Test-RejectedSource 'f(yield a:u8[*]):nil {} main():nil { let a:u8[*] f(a) }' 'yield'
    Test-RejectedSource 'f(yield a:u8[*]):nil {} main():nil { let a:u8[*] f(yield a) a[0] = 1 }' 'use after yield'
    Test-RejectedSource 'f(yield a:u8[*]):nil {} g(mut a:u8[*]):nil { f(yield a) } main():nil {}' 'owned dynamic'
    Test-RejectedSource 'f(mut a:u8[], const b:u8[]):nil {} main():nil { let a:u8[*] f(mut a,a) }' 'exclusive borrow'
    Test-RejectedSource 'f(const a:u8[], mut b:u8[]):nil {} main():nil { let a:u8[*] f(a,mut a) }' 'conflicting'
    Test-RejectedSource 'f(const a:u8[], yield b:u8[*]):nil {} main():nil { let a:u8[*] f(a,yield a) }' 'conflicting'
    Test-RejectedSource 'f(mut a:u8[*]):u8 { a.resize(3) return 1 } main():nil { let a:u8[*]={0} a[0] = f(mut a) }' 'conflicting'
    Test-RejectedSource 'f(const a:u8[]):nil {} main():nil { let a:u16[*] f(a) }' 'element type'
    Test-LenaProgram (Get-Content examples/hello.le -Raw) 'Привет, Лена!'
    $stream = [System.IO.MemoryStream]::new()
    $process = [Diagnostics.Process]::new()
    $process.StartInfo.FileName = (Resolve-Path build/test.exe).Path
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.RedirectStandardOutput = $true
    [void]$process.Start()
    $process.StandardOutput.BaseStream.CopyTo($stream)
    $process.WaitForExit()
    $expectedHex = 'D09FD180D0B8D0B2D0B5D1822C20D09BD0B5D0BDD0B0210D0A'
    if ($process.ExitCode -or [Convert]::ToHexString($stream.ToArray()) -ne $expectedHex) {
        throw 'Unexpected UTF-8 bytes'
    }
    $process.Dispose()
    $stream.Dispose()
    Write-Output 'OK UTF-8 bytes and CRLF'
    Test-LenaProgram (Get-Content examples/layout.le -Raw) '0,19' @('std/core/prelude.le')
    Test-LenaProgram 'import console as *
        echo(x:str):str { return x }
        main():nil {
            let a:str = "Лена🌙"
            let b = echo(a)
            println(b)
            println(@LLVM::extract(b, 1))
            println("")
            print("A\0B")
            println("!")
        }' ("Лена🌙,12,,A" + [char]0 + 'B!')
    Test-LenaProgram 'import console as *
        pack = type @LLVM::struct(@LLVM::int(8), @LLVM::int(32)) {}
        main():nil {
            let x = @LLVM::insert(@LLVM::zero(pack), 42, 1)
            println(@LLVM::extract(x, 1))
            println("a\"b\\c")
        }' '42,a"b\c'
    Test-RejectedSource 'import console as * main():nil { let x = @LLVM::extract("x",2) }' 'component index'
    Test-RejectedSource 'import console as * main():nil { let x = @LLVM::insert("x",1,0) }' 'invalid component literal'
    Test-RejectedSource 'pair = type @LLVM::struct(u8, u8) {} main():nil { let a:u17 let x = @LLVM::insert(@LLVM::zero(pair),a,0) }' 'component type mismatch'
    Test-RejectedSource 'import console as * main():nil { let x = "bad\q" }' 'invalid string escape'
    Test-RejectedSource 'import console as * main():nil { let x = "oops }' 'unterminated string'
    Test-RejectedSource 'import console as * main():nil { let x = u64("x") }' 'cannot cast'
    Test-RejectedSource 'import console as * main():nil { let x:u8 = "x" }' 'no text materializer'
    Test-LenaProgram (Get-Content examples/conversions.le -Raw) '0,256,0,0' @('std/core/prelude.le')
    Test-LenaProgram 'import console as *
        length = type @LLVM::struct(u8) {
            materialize(s:@Lena::text):self {
                return @LLVM::insert(@LLVM::zero(self), @Lena::size(s), 0)
            }
        }
        main():nil {
            let n:length = "abc"
            let s:str = "abc"
            println(@LLVM::extract(n, 0))
            println(s)
        }' '3,abc' @('std/core/prelude.le')
    $long = 'Лена' * 50
    Test-LenaProgram ('import console as * main():nil { println("' + $long + '") }') $long
    Set-Content build/test.le 'import console as * main():nil {
        let s = @LLVM::insert("abc", 100, 1)
        println(s)
    }' -Encoding ascii
    & ./build/lena.exe build/test.le build/test.o
    if ($LASTEXITCODE) { throw "String bound test did not compile" }
    & ld -e lena_start --subsystem console build/test.o -lkernel32 -o build/test.exe
    if ($LASTEXITCODE) { throw "Link failed" }
    $output = & ./build/test.exe
    if ($LASTEXITCODE -ne 2 -or $output) { throw "String capacity guard failed" }
    Write-Output 'OK string capacity'
    Test-LenaProgram (Get-Content examples/values.le -Raw) 'Σ=15' @('std/core/prelude.le')
    Test-LenaProgram (Get-Content examples/functions.le -Raw) '16,0,Лена' @('std/core/prelude.le')
    Test-LenaProgram "import console as * main():nil { putchar('A') putchar('Ж') putchar('雪') putchar('🌙') }" 'AЖ雪🌙' @('std/core/prelude.le')
    Test-LenaProgram 'import console as * empty():u8 { return 7 } main():nil { println(empty()) }' '7' @('std/core/prelude.le')
    Test-RejectedSource "main():nil {`n let x:u8 = 256`n}" ':2:13: literal out of range'
    Test-RejectedSource 'raw = type @LLVM::int(8) {} main():nil { let x:raw }' 'missing initializer'
    Test-RejectedSource 'raw = type @LLVM::int(8) { const DEFAULT:self = 256 } main():nil {}' 'DEFAULT out of range'
    Test-RejectedSource 'raw = type @LLVM::int(0) {} main():nil {}' 'supported width'
    Test-RejectedSource 'f(a:u8,b:u8):nil {} main():nil { f(1) }' 'too few'
    Test-RejectedSource 'f(a:u8):nil {} main():nil { f(1,2) }' 'too many'
    Test-RejectedSource 'f(a:u8):u8 {} main():nil {}' 'missing return'
    Test-RejectedSource "main():nil { let a:char = 'ab' }" 'one Unicode scalar'
    Test-RejectedSource "main():nil { let a:char = 'Л' let b = a + a }" 'operator not defined'
    Copy-Item std/core/prelude.le build/strict.le -Force
    Add-Content build/strict.le 'accept(x:u8):nil {}'
    Test-RejectedSource 'import console as * bits = mask~8 main():nil { let a:bits accept(a) }' 'expected u8, got bits' 'build/strict.le'
    Test-LenaProgram (Get-Content examples/rational.le -Raw) '3/4,3/4,0/1' @('std/core/prelude.le')
    $imports = 'import console as * import rational as *'
    Test-LenaProgram "$imports main():nil {
        let v = 18446744073709551615//6148914691236517205
        println(v.numerator) println(v.denominator)
        let a:u64 = 120 / 10 println(a)
    }" '3,1,12' @('std/core/prelude.le')
    # Compare Lena results with direct integer arithmetic on small inputs.
    $rng = [Random]::new(17)
    $expressions = @()
    $answers = @()
    foreach ($op in '+','-','*','/') {
        for ($i = 0; $i -lt 50; $i++) {
            $a = $rng.Next(0,100)
            $b = $rng.Next(1,100)
            $c = $rng.Next(1,100)
            $d = $rng.Next(1,100)
            $expressions += "println($a//$b $op $c//$d)"
            switch ($op) {
                '+' { $n = $a*$d+$b*$c; $den = $b*$d }
                '-' { $n = $a*$d-$b*$c; $den = $b*$d }
                '*' { $n = $a*$c; $den = $b*$d }
                '/' { $n = $a*$d; $den = $b*$c }
            }
            $g = [bigint]::GreatestCommonDivisor($n,$den)
            $answers += "$([bigint]$n/$g)//$([bigint]$den/$g)"
        }
    }
    Test-LenaProgram "$imports main():nil { $expressions }" ($answers -join ',') @('std/core/prelude.le') | Out-Null
    Write-Output 'OK 200 generated fraction expressions'
    $pair = 'pair = struct {
        x:u8 y:u8
        materialize(a:@Lena::integer "::" b:@Lena::integer):self {
            return { y = a, x = b }
        }
    }'
    Test-LenaProgram "$imports $pair main():nil { let p = 2::9 println(p.x) println(p.y) }" '9,2' @('std/core/prelude.le')
    Test-RejectedSource "$imports main():nil { let a = 3//0 }" 'denominator cannot be zero'
    Test-RejectedSource "$imports main():nil { let a = 3// }" 'second integer'
    Test-RejectedSource "$imports main():nil { let a = 3//4 println(a.bad) }" 'unknown field'
    Test-LenaProgram (Get-Content examples/fractions.le -Raw) '5//6' @('std/core/prelude.le')
    Test-LenaProgram "$imports main():nil {
        println(3//4)
        println(1//3 - 1//2)
        println(1//2 + 1//2)
        println(1//2 - 1//2)
        println(2//3 * 9//4)
        println(1//2 / 3//4)
        println(1//2 + 1//3 * 3//4)
        println((1//2 + 1//3) * 3//4)
        println((1//2 - 1//1) / (1//4 - 1//2))
        println(0//5 * (1//2 - 1//1))
        println(18446744073709551615//2 * 2//18446744073709551615)
        println(77)
    }" '3//4,-1//6,1//1,0//1,3//2,2//3,3//4,5//8,2//1,0//1,1//1,77' @('std/core/prelude.le')
    foreach ($expr in '1//2 / 0//1','18446744073709551615//1 + 1//1','18446744073709551615//1 * 2//1') {
        Set-Content build/test.le "import rational as * main():nil { let x = $expr }" -Encoding ascii
        & ./build/lena.exe build/test.le build/test.o std/core/prelude.le
        if ($LASTEXITCODE) { throw "Compilation failed: $expr" }
        & ld -e lena_start --subsystem console build/test.o -lkernel32 -o build/test.exe
        if ($LASTEXITCODE) { throw "Link failed" }
        & ./build/test.exe
        if ($LASTEXITCODE -ne 2) { throw "Expected runtime error: $expr" }
        Write-Output "OK guarded $expr"
    }
    Test-RejectedSource "$pair main():nil { let a = 2::256 }" 'field out of range'
    $conflict = $pair.Replace('::" b','//" b')
    Test-RejectedSource "$imports $conflict main():nil { let a = 3//4 }" 'ambiguous literal'
    Test-LenaProgram "$imports $conflict main():nil {
        let a:rational = 6//8 let b:pair = 6//8 println(a.numerator) println(b.x)
    }" '3,8' @('std/core/prelude.le')
    $stuck = $pair.Replace('return {', 'do { a = a } while (a != 0) return {')
    Test-RejectedSource "$stuck main():nil { let a = 1::2 }" 'step limit'
    $demo = Get-Content examples/demo.le -Raw
    Test-LenaProgram $demo '0' @('--no-prelude')
    Test-LenaProgram ($demo.Replace('::add','::xor')) '131070' @('--no-prelude')
    Test-LenaProgram (Get-Content examples/algebra.le -Raw) '8,6,15,1' @('std/core/prelude.le')
    Test-LenaProgram 'import console as * main():nil {
        let a:u8 let b:u64 = 18446744073709551615
        println(a - 1) println(b) println(b + 1)
        let c:u8 = 2 + 3 * 4 println(c) println((c + 1) * 2)
    }' '255,18446744073709551615,0,14,30' @('std/core/prelude.le')
    Test-LenaProgram 'import console as *
        show(n:u8):nil {
            let b:u8[2]
            b[1] = n
            println(b[1])
        }
        main():nil { show(10) println(0) println(10000000000000000000) }
    ' '10,0,10000000000000000000' @('std/core/prelude.le')
    Test-LenaError 'let x:u8 = 256' 'out of range'
    Test-LenaError 'let x:u8 let y:u17 println(x + y)' 'type mismatch'
    Test-LenaError 'let a:u8 let a:u8' 'duplicate'
    Test-LenaError 'let a:u8[2] @Windows::write(a, 0) println(a)' 'expected'
    Set-Content build/test.le 'main():nil { println(1) }' -Encoding ascii
    $log = & ./build/lena.exe build/test.le build/test.o 2>&1
    if (!$LASTEXITCODE -or "$log" -notmatch 'unknown procedure') { throw "Missing import accepted" }
    Write-Output 'OK missing import'
    Set-Content build/test.le 'main():nil { let b:u8[2] b[2] = 9 }' -Encoding ascii
    & ./build/lena.exe build/test.le build/test.o std/core/prelude.le
    if ($LASTEXITCODE) { throw "Compilation failed" }
    & ld -e lena_start --subsystem console build/test.o -lkernel32 -o build/test.exe
    if ($LASTEXITCODE) { throw "Link failed" }
    & ./build/test.exe
    if ($LASTEXITCODE -ne 2) { throw "Missing bounds check" }
    Write-Output 'OK bounds check'
    foreach ($expr in @('floor_i32(-2147483648.25)', 'ceil_i32(2147483647.25)',
                         'nearest_i32(2147483647.5)', 'i32(f64::NAN)', 'i32(f32::INFINITY)')) {
        Set-Content build/test.le "import rounding as * main():nil { let x = $expr }" -Encoding ascii
        & ./build/lena.exe build/test.le build/test
        if ($LASTEXITCODE) { throw "Compilation failed for $expr" }
        & ./build/test.exe
        if ($LASTEXITCODE -ne 2) { throw "Missing conversion guard for $expr" }
        Write-Output "OK guarded $expr"
    }
    $summary = & ./build/lena.exe examples/morphisms.le --inspect kilometer
    if ($LASTEXITCODE -or "$summary" -notmatch 'Parent: f64' -or
        "$summary" -notmatch 'kilometer -> meter' -or "$summary" -notmatch 'SCALE: 1000') {
        throw "Missing type information $summary"
    }
    Write-Output 'OK inspect parent, constants and morphism'
    foreach ($body in @('let x:i32 = 0 let p:P = P(x)', 'let p:P = 1 p = p - 1',
                        'let n:f64 = f64::NAN let bad:Rate = Rate(n)',
                        'let n:f64 = 100.5 let bad:Rate = Rate(n)')) {
        Set-Content build/test.le "P = {x:i32 | x > 0} Rate = {x:f64 | x >= 0.0 and x <= 100.0} main():nil { $body }" -Encoding ascii
        & ./build/lena.exe build/test.le build/test
        if ($LASTEXITCODE) { throw "Compilation failed for $body" }
        & ./build/test.exe
        if ($LASTEXITCODE -ne 2) { throw "Missing runtime refinement check for $body" }
        Write-Output "OK guarded $body"
    }
} finally {
    Pop-Location
}
