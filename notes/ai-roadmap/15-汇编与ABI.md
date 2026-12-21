# 汇编与ABI

入门 · 15/38 · [图谱](README.md)

## 核心原理

调用约定规定参数位置和寄存器保存责任。

## 项目阅读入口

[04-asm-insight/Services/DisassemblyService.cs](../../04-asm-insight/Services/DisassemblyService.cs)

## 动手验证

用Windows x64五个整数参数定位前四个寄存器和栈参数。

## 复盘记录

- 输入与预期结果
- 实际输出或推导过程
- 改变一个前提后，调用约定规定参数位置和寄存器保存责任这一判断如何影响实验结果？

[死代码删除](14-死代码删除.md) ← 学习顺序 → [MLIR方言](16-MLIR方言.md)
