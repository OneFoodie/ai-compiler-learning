; mini-newpm 演示输入：循环内有公共子表达式、循环不变量和死代码
define double @work(double %x, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]
  %k1 = fmul double %x, 2.000000e+00
  %k2 = fmul double 2.000000e+00, %x
  %acc.next = fadd double %acc, %k1
  %dead = fadd double %acc, %k2
  %i.next = add i32 %i, 1
  %cond = icmp slt i32 %i.next, %n
  br i1 %cond, label %loop, label %exit
exit:
  ret double %acc.next
}
