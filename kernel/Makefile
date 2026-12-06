# 精简体积: 尺寸优化, 去除 unbnkrner 表
ccflags-y += -Os -fno-unwind-tables -fno-asynchronous-unwind-tables

# 单模块 bnkrn.ko, 合并全部 .o (外部编译 make M=... modules 产出 bnkrn.ko)
obj-m += bnkrn.o
bnkrn-y := sym.o memory.o process.o entry.o hide.o kgsl.o gyro.o gyro_sock.o nlcomm.o clonebp.o wrpbp.o ace.o bnkrn_cfg.o pagehook.o sharemem.o
# v3 扩展: 诊断旁路 / mm 变动监视 / 内存差异快照 / 指针反查 / 断点条件
bnkrn-y += bnkrn_diag.o mmuwatch.o bnkrn_snap.o ptrscan.o cond.o
# v4 移植: 共享 EL0 hook / 模块自隐藏
bnkrn-y += el0t.o modhide.o
