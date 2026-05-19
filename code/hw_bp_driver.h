#ifndef HW_BP_DRIVER_H
#define HW_BP_DRIVER_H
#include <linux/ioctl.h>
#include <linux/types.h>

/* ============================================================
 * ARM64 硬件断点驱动
 * 版本: 1.0
 * 兼容设备: niuto01
 * ============================================================ */

// 设备名称与路径
#define HW_BP_DEVICE_NAME   "niuto01"
#define HW_BP_DEV_PATH      "/dev/niuto01"
#define HW_BP_MAGIC         0xE0

/* ---- ioctl 命令码定义 ---- */
// 设置硬件断点
#define HW_BP_INST          _IOWR(HW_BP_MAGIC, 0x01, struct hw_bp_request)
// 移除硬件断点
#define HW_BP_UNINST        _IOW (HW_BP_MAGIC, 0x02, __u64)
// 暂停指定断点
#define HW_BP_SUSPEND       _IOW (HW_BP_MAGIC, 0x03, __u64)
// 恢复指定断点
#define HW_BP_RESUME        _IOW (HW_BP_MAGIC, 0x04, __u64)
// 设置寄存器修改配置
#define HW_BP_SET_REG       _IOW (HW_BP_MAGIC, 0x05, struct reg_modify_request)
// 清除寄存器修改配置
#define HW_BP_CLEAR_REG     _IOW (HW_BP_MAGIC, 0x06, __u64)
// 获取进程下所有线程TID
#define HW_BP_GET_TASKS     _IOWR(HW_BP_MAGIC, 0x07, struct task_list_request)

/* ---- 硬件断点类型 (ARM64 DBGBCR.BT) ---- */
// 执行断点
#define HW_BP_TYPE_EXEC     0x0
// 读断点
#define HW_BP_TYPE_READ     0x5
// 写断点
#define HW_BP_TYPE_WRITE    0x6
// 访问断点(读/写)
#define HW_BP_TYPE_ACCESS   0x7

/* ---- 断点监听长度 ---- */
#define HW_BP_LEN_1         0x01
#define HW_BP_LEN_2         0x03
#define HW_BP_LEN_4         0x0F
#define HW_BP_LEN_8         0xFF

/* ---- 最大容量限制 ---- */
// 最大硬件断点数量(ARM64通常最多6个)
#define MAX_HW_BREAKPOINTS  6
// 单次最多修改寄存器数
#define MAX_REG_MODIFY      32
// 单次最多获取线程数
#define MAX_TASK_COUNT      256

/* ============================================================
 * 内核/用户态共享数据结构
 * ============================================================ */

/* 设置/移除硬件断点请求结构体 */
struct hw_bp_request {
    __s32   tid;            /* 入参: 目标线程ID */
    __u64   addr;           /* 入参: 断点虚拟地址 */
    __s32   len;            /* 入参: 监听长度(HW_BP_LEN_*) */
    __s32   type;           /* 入参: 断点类型 */
    __u64   handle;         /* 出参: 断点唯一标识(0=失败) */
};

/* 单条寄存器修改项 */
struct reg_modify_entry {
    __s32   reg_index;      /* 寄存器序号: FP/SIMD 0-31 */
    __s32   reg_type;       /* 0=单精度浮点,1=双精度浮点,2=向量 */
    union {
        __u32   f32;        // 32位浮点值
        __u64   f64;        // 64位浮点值
        __u64   u64;        // 64位整数值
    } value;
};

/* 批量寄存器修改请求 */
struct reg_modify_request {
    __u64   handle;                             /* 入参: 断点句柄 */
    __s32   count;                              /* 入参: 待修改寄存器数量 */
    struct  reg_modify_entry entries[MAX_REG_MODIFY]; /* 寄存器修改列表 */
};

/* 获取进程线程列表请求 */
struct task_list_request {
    __s32   pid;            /* 入参: 目标进程PID */
    __s32   count;          /* 出参: 返回的线程数量 */
    __s32   tids[MAX_TASK_COUNT]; /* 出参: 线程ID数组 */
};

#endif /* HW_BP_DRIVER_H */
