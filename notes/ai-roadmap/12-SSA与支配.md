# SSA与支配

入门 · 12/38 · [图谱](README.md)

## 核心原理

普通使用点必须被定义支配，phi按入边取值。

## 项目阅读入口

[03-llvm-newpm/src/mini_mem2reg.cpp](../../03-llvm-newpm/src/mini_mem2reg.cpp)

## 动手验证

为两分支赋值的变量插入phi，列出前驱和值。

## 复盘记录

- 输入与预期结果
- 实际输出或推导过程
- 改变一个前提后，普通使用点必须被定义支配，phi按入边取值这一判断如何影响实验结果？

[LLVM IR与CFG](11-LLVM IR与CFG.md) ← 学习顺序 → [常量折叠](13-常量折叠.md)
