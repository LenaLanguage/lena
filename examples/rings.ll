; Run with lli examples/rings.ll. Zero means all checks passed.
define i32 @main() {
  %sum = add i17 5, 3
  %product = mul i17 5, 3
  %wrap = add i17 131071, 1
  %diff = sub i17 0, 1
  %symdiff = xor i17 5, 3
  %intersection = and i17 5, 3
  %identity = and i17 5, 131071
  %cancel = xor i17 5, 5
  %a = icmp eq i17 %sum, 8
  %b = icmp eq i17 %product, 15
  %c = icmp eq i17 %wrap, 0
  %d = icmp eq i17 %diff, 131071
  %e = icmp eq i17 %symdiff, 6
  %f = icmp eq i17 %intersection, 1
  %g = icmp eq i17 %identity, 5
  %h = icmp eq i17 %cancel, 0
  %ab = and i1 %a, %b
  %cd = and i1 %c, %d
  %ef = and i1 %e, %f
  %gh = and i1 %g, %h
  %r = and i1 %ab, %cd
  %m = and i1 %ef, %gh
  %ok = and i1 %r, %m
  %status = select i1 %ok, i32 0, i32 1
  ret i32 %status
}
