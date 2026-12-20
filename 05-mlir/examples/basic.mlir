func.func @main() -> i32 {
  %0 = mini.constant 5 : i32
  %1 = mini.constant 3 : i32
  %2 = mini.add %0, %1 : i32
  %3 = mini.mul %2, %1 : i32
  return %3 : i32
}
