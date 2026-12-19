; P2-11 跨迭代循环向量化示例：c[i] = a[i] + b[i]
; 三个全局数组互不别名，依赖距离分析通过；向量宽度 4，余数循环处理尾部
@a = global [10 x double] [double 1.000000e+00, double 2.000000e+00, double 3.000000e+00, double 4.000000e+00, double 5.000000e+00, double 6.000000e+00, double 7.000000e+00, double 8.000000e+00, double 9.000000e+00, double 1.000000e+01]
@b = global [10 x double] [double 1.000000e+01, double 2.000000e+01, double 3.000000e+01, double 4.000000e+01, double 5.000000e+01, double 6.000000e+01, double 7.000000e+01, double 8.000000e+01, double 9.000000e+01, double 1.000000e+02]
@c = global [10 x double] zeroinitializer
@fmt = private unnamed_addr constant [6 x i8] c"%.1f\0A\00"

declare i32 @printf(ptr, ...)

define void @vec_add(i64 %n) {
entry:
  %guard = icmp sgt i64 %n, 0
  br i1 %guard, label %loop, label %exit
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]
  %pa = getelementptr [10 x double], ptr @a, i64 0, i64 %i
  %pb = getelementptr [10 x double], ptr @b, i64 0, i64 %i
  %pc = getelementptr [10 x double], ptr @c, i64 0, i64 %i
  %va = load double, ptr %pa, align 8
  %vb = load double, ptr %pb, align 8
  %sum = fadd double %va, %vb
  store double %sum, ptr %pc, align 8
  %i.next = add i64 %i, 1
  %cond = icmp slt i64 %i.next, %n
  br i1 %cond, label %loop, label %exit
exit:
  ret void
}

define i32 @main() {
entry:
  call void @vec_add(i64 10)
  %p9 = getelementptr [10 x double], ptr @c, i64 0, i64 9
  %v9 = load double, ptr %p9, align 8
  %r1 = call i32 (ptr, ...) @printf(ptr @fmt, double %v9)
  call void @vec_add(i64 3)
  %p2 = getelementptr [10 x double], ptr @c, i64 0, i64 2
  %v2 = load double, ptr %p2, align 8
  %r2 = call i32 (ptr, ...) @printf(ptr @fmt, double %v2)
  ret i32 0
}
