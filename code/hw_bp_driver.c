/* ============================================================
 * hw_bp_driver.c
 * ARM64 硬件断点驱动
 * 接口兼容: niuto01
 * ============================================================ */

// 内核打印前缀
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/mm_types.h>
#include <linux/spinlock.h>
#include <linux/list.h>
#include <linux/string.h>
#include <linux/dirent.h>
#include <asm/debug-monitors.h>
#include <asm/hw_breakpoint.h>
#include <asm/cpufeature.h>
#include <asm/thread_info.h>
#include "hw_bp_driver.h"

/* ---- ARM64 调试寄存器定义 ---- */
// 最大硬件断点编号
#define ARM64_DBG_REG_NAME_MAX  6
#define ARM64_DBG_REG_BASE      0x100

/* DBGBCR_EL1 控制位定义 */
// 断点使能位
#define DBG_BCR_ENABLE          BIT(0)
// PM位：允许EL0/EL1访问
#define DBG_BCR_PM              BIT(1)
// 断点类型字段
#define DBG_BCR_TYPE(v)         (((v) & 0xF) << 3)
#define DBG_BCR_TYPE_EXEC       DBG_BCR_TYPE(0x0)
#define DBG_BCR_TYPE_LOAD       DBG_BCR_TYPE(0x1)
#define DBG_BCR_TYPE_STORE      DBG_BCR_TYPE(0x2)
#define DBG_BCR_TYPE_ALL        DBG_BCR_TYPE(0x3)
// 字节地址选择位
#define DBG_BCR_BAS(v)          (((v) & 0xFF) << 5)
#define DBG_BCR_HMC             BIT(13)
#define DBG_BCR_SSC(v)          (((v) & 0x3) << 14)
#define DBG_BCR_LBN(v)          (((v) & 0xF) << 16)
#define DBG_BCR_BT(v)           (((v) & 0xF) << 20)

/* 活动断点节点结构体 */
struct hw_bp_node {
    struct list_head    list;       // 链表节点
    u64                 handle;     // 断点唯一标识
    pid_t               tid;        // 目标线程ID
    int                 bp_idx;     // 硬件断点槽位 0~5
    u64                 addr;       // 断点地址
    int                 type;       // 断点类型
    int                 len;        // 监听长度
    bool                active;     // 是否激活
    bool                suspended;  // 是否暂停
    struct reg_modify_request reg_cfg; // 寄存器修改配置
};

// 全局断点链表
static LIST_HEAD(g_bp_list);
// 断点操作自旋锁
static DEFINE_SPINLOCK(g_bp_lock);
// 断点句柄自增计数器
static atomic64_t g_handle_counter = ATOMIC64_INIT(1);

// 字符设备相关全局变量
static dev_t          g_devno;      // 设备号
static struct cdev    g_cdev;       // 字符设备对象
static struct class  *g_class;     // 设备类
static struct device *g_device;    // 设备实例

/* ============================================================
 * 内部工具函数
 * ============================================================ */

// 获取硬件断点最大槽位数量
static inline int num_bp_slots(void)
{
    return (int)hw_breakpoint_slots(TYPE_INST);
}

// 根据句柄查找断点节点
static struct hw_bp_node *bp_find(u64 handle)
{
    struct hw_bp_node *n;
    list_for_each_entry(n, &g_bp_list, list) {
        if (n->handle == handle)
            return n;
    }
    return NULL;
}

/*
 * 对指定线程设置/取消硬件断点
 * 通过ptrace机制直接修改线程调试寄存器
 */
static int bp_commit_to_thread(pid_t tid, int idx, u64 addr,
                               u32 bcr, bool enable)
{
    struct task_struct *tsk;
    struct user_hwdebug_state dreg_state;
    int ret;

    if (idx >= MAX_HW_BREAKPOINTS)
        return -EINVAL;

    rcu_read_lock();
    // 根据TID找到任务结构体
    tsk = pid_task(find_vpid(tid), PIDTYPE_PID);
    if (!tsk) {
        rcu_read_unlock();
        return -ESRCH;
    }
    get_task_struct(tsk);
    rcu_read_unlock();

    memset(&dreg_state, 0, sizeof(dreg_state));
    // 要写入的寄存器数量
    dreg_state.dbg_info = idx + 1;
    dreg_state.dbg_regs[idx].addr = addr;
    dreg_state.dbg_regs[idx].ctrl = enable ? bcr : 0;

    // 当前线程：直接写硬件寄存器
    if (tsk == current) {
        write_wb_reg(idx * 2 + 0, addr);       // DBGBVRn 地址寄存器
        write_wb_reg(idx * 2 + 1, enable ? bcr : 0); // DBGBCRn 控制寄存器
        isb(); // 指令同步屏障
    } else {
        // 其他线程：修改线程结构体，调度时自动刷新
        struct thread_struct *thr = &tsk->thread;
#ifdef CONFIG_HAVE_HW_BREAKPOINT
        if (enable) {
            thr->debug.dbg_watch_regs[idx].addr = addr;
            thr->debug.dbg_watch_regs[idx].ctrl = bcr;
        } else {
            thr->debug.dbg_watch_regs[idx].addr = 0;
            thr->debug.dbg_watch_regs[idx].ctrl = 0;
        }
        // 标记需要恢复时更新
        set_tsk_thread_flag(tsk, TIF_SINGLESTEP);
        set_tsk_thread_flag(tsk, TIF_NOTIFY_RESUME);
#endif
    }

    put_task_struct(tsk);
    return 0;
}

// 构建DBGBCR控制寄存器值
static u32 build_dbgbcr(int type, int len)
{
    // PM=1：允许EL0/EL1触发
    u32 cr = DBG_BCR_PM;

    /* 字节地址选择 BAS */
    switch (len) {
    case 1:  cr |= DBG_BCR_BAS(0x01); break;
    case 2:  cr |= DBG_BCR_BAS(0x03); break;
    case 4:  cr |= DBG_BCR_BAS(0x0F); break;
    case 8:  cr |= DBG_BCR_BAS(0xFF); break;
    default: cr |= DBG_BCR_BAS(0x0F); break; // 默认4字节
    }

    /* 断点类型 */
    switch (type) {
    case HW_BP_TYPE_EXEC:   cr |= DBG_BCR_ENABLE | DBG_BCR_TYPE_EXEC; break;
    case HW_BP_TYPE_READ:   cr |= DBG_BCR_ENABLE | DBG_BCR_TYPE_LOAD; break;
    case HW_BP_TYPE_WRITE:  cr |= DBG_BCR_ENABLE | DBG_BCR_TYPE_STORE; break;
    case HW_BP_TYPE_ACCESS: cr |= DBG_BCR_ENABLE | DBG_BCR_TYPE_ALL; break;
    default:
        cr |= DBG_BCR_ENABLE | DBG_BCR_TYPE_EXEC; break;
    }

    return cr;
}

// 为指定线程查找空闲硬件断点槽位
static int find_free_slot(pid_t tid)
{
    struct hw_bp_node *n;
    unsigned long used = 0;
    int i;

    // 标记该线程已占用的槽位
    list_for_each_entry(n, &g_bp_list, list) {
        if (n->tid == tid && n->active && !n->suspended)
            used |= BIT(n->bp_idx);
    }

    // 查找第一个空闲槽位
    for (i = 0; i < MAX_HW_BREAKPOINTS; i++) {
        if (!(used & BIT(i)))
            return i;
    }

    // 无空闲槽位
    return -EBUSY;
}

/* ============================================================
 * IOCTL 处理函数
 * ============================================================ */

// 设置硬件断点
static long ioctl_inst(void __user *arg)
{
    struct hw_bp_request req;
    struct hw_bp_node *node;
    int slot;
    u32 bcr;
    long ret;

    if (copy_from_user(&req, arg, sizeof(req)))
        return -EFAULT;

    // 查找空闲槽位
    slot = find_free_slot(req.tid);
    if (slot < 0)
        return slot;

    // 构建控制寄存器值
    bcr = build_dbgbcr(req.type, req.len);

    // 写入硬件
    ret = bp_commit_to_thread(req.tid, slot, req.addr, bcr, true);
    if (ret)
        return ret;

    // 创建断点节点
    node = kzalloc(sizeof(*node), GFP_KERNEL);
    if (!node) {
        bp_commit_to_thread(req.tid, slot, 0, 0, false);
        return -ENOMEM;
    }

    node->handle   = (u64)atomic64_inc_return(&g_handle_counter);
    node->tid      = req.tid;
    node->bp_idx   = slot;
    node->addr     = req.addr;
    node->type     = req.type;
    node->len      = req.len;
    node->active   = true;
    node->suspended = false;

    // 加入全局链表
    spin_lock(&g_bp_lock);
    list_add_tail(&node->list, &g_bp_list);
    spin_unlock(&g_bp_lock);

    // 回写句柄到用户态
    req.handle = node->handle;
    if (copy_to_user(arg, &req, sizeof(req))) {
        // 失败回滚
        bp_commit_to_thread(req.tid, slot, 0, 0, false);
        spin_lock(&g_bp_lock);
        list_del(&node->list);
        spin_unlock(&g_bp_lock);
        kfree(node);
        return -EFAULT;
    }

    pr_info("已设置断点 标识=%llu 线程=%d 槽位=%d 地址=0x%llx 类型=%d 长度=%d",
            node->handle, req.tid, slot, req.addr, req.type, req.len);
    return 0;
}

// 移除硬件断点
static long ioctl_uninst(void __user *arg)
{
    u64 handle;
    struct hw_bp_node *n;

    if (copy_from_user(&handle, arg, sizeof(handle)))
        return -EFAULT;

    spin_lock(&g_bp_lock);
    n = bp_find(handle);
    if (!n) {
        spin_unlock(&g_bp_lock);
        return -EINVAL;
    }
    list_del(&n->list);
    spin_unlock(&g_bp_lock);

    // 关闭硬件断点
    bp_commit_to_thread(n->tid, n->bp_idx, 0, 0, false);
    pr_info("已移除断点 标识=%llu 线程=%d 槽位=%d", handle, n->tid, n->bp_idx);
    kfree(n);
    return 0;
}

// 暂停断点
static long ioctl_suspend(void __user *arg)
{
    u64 handle;
    struct hw_bp_node *n;

    if (copy_from_user(&handle, arg, sizeof(handle)))
        return -EFAULT;

    spin_lock(&g_bp_lock);
    n = bp_find(handle);
    if (!n || n->suspended) {
        spin_unlock(&g_bp_lock);
        return n ? 0 : -EINVAL;
    }
    n->suspended = true;
    spin_unlock(&g_bp_lock);

    // 禁用硬件
    bp_commit_to_thread(n->tid, n->bp_idx, n->addr, 0, false);
    pr_debug("已暂停断点 标识=%llu", handle);
    return 0;
}

// 恢复断点
static long ioctl_resume(void __user *arg)
{
    u64 handle;
    struct hw_bp_node *n;
    u32 bcr;

    if (copy_from_user(&handle, arg, sizeof(handle)))
        return -EFAULT;

    spin_lock(&g_bp_lock);
    n = bp_find(handle);
    if (!n || !n->suspended) {
        spin_unlock(&g_bp_lock);
        return n ? 0 : -EINVAL;
    }
    n->suspended = false;
    spin_unlock(&g_bp_lock);

    // 重新使能
    bcr = build_dbgbcr(n->type, n->len);
    bp_commit_to_thread(n->tid, n->bp_idx, n->addr, bcr, true);
    pr_debug("已恢复断点 标识=%llu", handle);
    return 0;
}

// 设置寄存器修改配置
static long ioctl_set_reg(void __user *arg)
{
    struct reg_modify_request req;
    struct hw_bp_node *n;

    if (copy_from_user(&req, arg, sizeof(req)))
        return -EFAULT;
    if (req.count < 0 || req.count > MAX_REG_MODIFY)
        return -EINVAL;

    spin_lock(&g_bp_lock);
    n = bp_find(req.handle);
    if (!n) {
        spin_unlock(&g_bp_lock);
        return -EINVAL;
    }
    memcpy(&n->reg_cfg, &req, sizeof(req));
    spin_unlock(&g_bp_lock);

    pr_debug("已设置寄存器配置 标识=%llu 数量=%d", req.handle, req.count);
    return 0;
}

// 清除寄存器修改配置
static long ioctl_clear_reg(void __user *arg)
{
    u64 handle;
    struct hw_bp_node *n;

    if (copy_from_user(&handle, arg, sizeof(handle)))
        return -EFAULT;

    spin_lock(&g_bp_lock);
    n = bp_find(handle);
    if (n) {
        memset(&n->reg_cfg, 0, sizeof(n->reg_cfg));
    }
    spin_unlock(&g_bp_lock);

    return 0;
}

// 获取指定进程的所有线程TID
static long ioctl_get_tasks(void __user *arg)
{
    struct task_list_request req;
    struct task_struct *leader, *t;
    int count = 0;

    if (copy_from_user(&req, arg, sizeof(req)))
        return -EFAULT;

    rcu_read_lock();
    leader = pid_task(find_vpid(req.pid), PIDTYPE_PID);
    if (!leader) {
        rcu_read_unlock();
        return -ESRCH;
    }

    // 遍历线程组
    for_each_thread(leader, t) {
        if (count >= MAX_TASK_COUNT)
            break;
        req.tids[count++] = t->pid;
    }
    rcu_read_lock();

    req.count = count;
    if (copy_to_user(arg, &req, sizeof(req)))
        return -EFAULT;

    return 0;
}

/* ============================================================
 * 文件操作接口
 * ============================================================ */

// ioctl 分发入口
static long hw_bp_ioctl(struct file *filp, unsigned int cmd,
                        unsigned long arg)
{
    switch (cmd) {
    case HW_BP_INST:
        return ioctl_inst((void __user *)arg);
    case HW_BP_UNINST:
        return ioctl_uninst((void __user *)arg);
    case HW_BP_SUSPEND:
        return ioctl_suspend((void __user *)arg);
    case HW_BP_RESUME:
        return ioctl_resume((void __user *)arg);
    case HW_BP_SET_REG:
        return ioctl_set_reg((void __user *)arg);
    case HW_BP_CLEAR_REG:
        return ioctl_clear_reg((void __user *)arg);
    case HW_BP_GET_TASKS:
        return ioctl_get_tasks((void __user *)arg);
    default:
        return -EINVAL;
    }
}

// 设备打开
static int hw_bp_open(struct inode *inode, struct file *filp)
{
    pr_info("设备被打开 进程PID=%d", current->pid);
    return 0;
}

// 设备关闭
static int hw_bp_release(struct inode *inode, struct file *filp)
{
    pr_info("设备被关闭 进程PID=%d", current->pid);
    return 0;
}

// 文件操作集合
static const struct file_operations hw_bp_fops = {
    .owner          = THIS_MODULE,
    .open           = hw_bp_open,
    .release        = hw_bp_release,
    .unlocked_ioctl = hw_bp_ioctl,
    .compat_ioctl   = hw_bp_ioctl,
};

/* ============================================================
 * 模块初始化与卸载
 * ============================================================ */

// 模块加载入口
static int __init hw_bp_init(void)
{
    int ret;

    pr_info("硬件断点驱动 版本v1.0 加载成功");
    pr_info("最大支持断点数量: %d", num_bp_slots());

    // 分配字符设备号
    ret = alloc_chrdev_region(&g_devno, 0, 1, HW_BP_DEVICE_NAME);
    if (ret) {
        pr_err("分配设备号失败: %d", ret);
        return ret;
    }

    // 创建设备类
    g_class = class_create(THIS_MODULE, "hw_bp_class");
    if (IS_ERR(g_class)) {
        ret = PTR_ERR(g_class);
        goto err_region;
    }

    // 初始化并注册字符设备
    cdev_init(&g_cdev, &hw_bp_fops);
    ret = cdev_add(&g_cdev, g_devno, 1);
    if (ret) {
        pr_err("注册字符设备失败: %d", ret);
        goto err_class;
    }

    // 创建设备节点 /dev/niuto01
    g_device = device_create(g_class, NULL, g_devno, NULL,
                             HW_BP_DEVICE_NAME);
    if (IS_ERR(g_device)) {
        ret = PTR_ERR(g_device);
        goto err_cdev;
    }

    pr_info("驱动初始化完成 设备: %s 主设备号=%d", HW_BP_DEV_PATH, MAJOR(g_devno));
    return 0;

err_cdev:
    cdev_del(&g_cdev);
err_class:
    class_destroy(g_class);
err_region:
    unregister_chrdev_region(g_devno, 1);
    return ret;
}

// 模块卸载入口
static void __exit hw_bp_exit(void)
{
    struct hw_bp_node *n, *tmp;

    // 安全释放所有断点
    list_for_each_entry_safe(n, tmp, &g_bp_list, list) {
        bp_commit_to_thread(n->tid, n->bp_idx, 0, 0, false);
        list_del(&n->list);
        kfree(n);
    }

    // 销毁字符设备
    device_destroy(g_class, g_devno);
    cdev_del(&g_cdev);
    class_destroy(g_class);
    unregister_chrdev_region(g_devno, 1);

    pr_info("硬件断点驱动已卸载");
}

module_init(hw_bp_init);
module_exit(hw_bp_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("硬件断点驱动开发组");
MODULE_DESCRIPTION("ARM64 硬件断点驱动(兼容niuto01)");
MODULE_VERSION("1.0");
