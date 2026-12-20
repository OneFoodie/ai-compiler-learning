func.func @fold_cse_dce(%x: i32) -> i32 {
  %c4 = mini.constant 4 : i32
  %c5 = mini.constant 5 : i32
  %zero = mini.constant 0 : i32

  %sum1 = mini.add %c4, %c5 : i32
  %sum2 = mini.add %c5, %c4 : i32
  %dead = mini.mul %sum1, %c5 : i32

  %sum3 = mini.add %sum1, %zero : i32
  %prod1 = mini.mul %x, %sum3 : i32
  %prod2 = mini.mul %sum3, %x : i32
  %diff = mini.sub %prod1, %prod2 : i32
  %result = mini.add %prod1, %prod2 : i32

  mini.print %result : i32
  return %result : i32
}
