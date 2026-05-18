//引入Linux内核标准头文件
#include <linux/module.h>        //内核模块基础头文件
#include <linux/tty.h>           //终端串口相关内核头文件
#include <linux/miscdevice.h>    //Linux杂项设备驱动头文件
#include "comm.h"                //自定义通用通讯指令头文件
#include "memory.h"              //自定义内存读写功能头文件
#include "process.h"             //自定义进程操作功能头文件


//定义驱动设备名称：zako
#define DEVICE_NAME "zako"

/**
 * @brief 驱动设备打开回调函数
 * @param node 设备节点结构体
 * @param file 文件操作结构体
 * @return 执行成功返回0
 */
int dispatch_open(struct inode *node, struct file *file)
{
	return 0; //打开设备直接返回成功
}

/**
 * @brief 驱动设备关闭回调函数
 * @param node 设备节点结构体
 * @param file 文件操作结构体
 * @return 执行成功返回0
 */
int dispatch_close(struct inode *node, struct file *file)
{
	return 0; //关闭设备直接返回成功
}

/**
 * @brief 驱动IO控制指令处理核心函数
 * @param file 文件句柄
 * @param cmd 上层下发的功能指令码
 * @param arg 用户层传递的参数地址
 * @return 执行结果 0成功 / -1失败
 */
long dispatch_ioctl(struct file *const file, unsigned int const cmd, unsigned long const arg)
{
	static COPY_MEMORY cm;       //静态内存读写参数结构体
	static MODULE_BASE mb;       //静态模块基址获取结构体
	static char key[0x100] = {0};//静态密钥存储数组
	static char name[0x100] = {0};//静态进程/模块名存储数组
	static bool is_verified = false;//静态密钥校验状态标记

	//指令：初始化校验密钥，未校验状态下接收密钥
	if (cmd == OP_INIT_KEY && !is_verified)
	{
		//从用户空间拷贝密钥数据到内核空间
		if (copy_from_user(key, (void __user *)arg, sizeof(key) - 1) != 0)
		{
			return -1; //拷贝失败返回错误
		}
	}

	//判断上层下发的各类功能指令
	switch (cmd)
	{
		//指令：读取进程内存
	case OP_READ_MEM:
	{
		//把用户层传入的内存读取参数拷贝到内核
		if (copy_from_user(&cm, (void __user *)arg, sizeof(cm)) != 0)
		{
			return -1;
		}
		//调用内核函数读取指定PID进程指定地址内存数据
		if (read_process_memory(cm.pid, cm.addr, cm.buffer, cm.size) == false)
		{
			return -1;
		}
		break;
	}
		//指令：写入进程内存
	case OP_WRITE_MEM:
	{
		//拷贝用户层写入内存参数至内核
		if (copy_from_user(&cm, (void __user *)arg, sizeof(cm)) != 0)
		{
			return -1;
		}
		//调用内核函数向指定进程指定地址写入数据
		if (write_process_memory(cm.pid, cm.addr, cm.buffer, cm.size) == false)
		{
			return -1;
		}
		break;
	}
		//指令：获取进程内模块/so文件基址
	case OP_MODULE_BASE:
	{
		//拷贝参数+拷贝模块名称
		if (copy_from_user(&mb, (void __user *)arg, sizeof(mb)) != 0 || copy_from_user(name, (void __user *)mb.name, sizeof(name) - 1) != 0)
		{
			return -1;
		}
		//根据进程PID+模块名获取内核层真实基址
		mb.base = get_module_base(mb.pid, name);
		//把获取到的基址数据传回用户层
		if (copy_to_user((void __user *)arg, &mb, sizeof(mb)) != 0)
		{
			return -1;
		}
		break;
	}
		//未知指令直接跳过
	default:
		break;
	}
	return 0;
}

//绑定驱动文件操作方法集合
struct file_operations dispatch_functions = {
	.owner = THIS_MODULE,       //归属当前内核模块
	.open = dispatch_open,     //绑定打开设备函数
	.release = dispatch_close,  //绑定关闭设备函数
	.unlocked_ioctl = dispatch_ioctl,//绑定IO控制核心处理函数
};

//注册Linux杂项设备驱动结构体
struct miscdevice misc = {
	.minor = MISC_DYNAMIC_MINOR,//动态分配设备次设备号
	.name = DEVICE_NAME,        //设备名称
	.fops = &dispatch_functions,//绑定文件操作函数集
};

/**
 * @brief 内核模块加载入口函数
 * @return 注册设备结果
 */
int __init driver_entry(void)
{
	int ret;
	//打印驱动加载启动日志
	printk(KERN_INFO "=============================================\n");
	printk(KERN_INFO "[杂鱼驱动] 驱动正在加载中...\n");
	printk(KERN_INFO "[杂鱼驱动] 作者: 樱花团队\n");
	printk(KERN_INFO "[杂鱼驱动] 电报群: t.me/yhtd666\n");
	printk(KERN_INFO "=============================================\n");
	
	//注册杂项设备到Linux内核
	ret = misc_register(&misc);
	if (ret == 0) {
		//注册成功日志
		printk(KERN_INFO "[杂鱼驱动] 设备节点创建成功: /dev/%s\n", DEVICE_NAME);
		printk(KERN_INFO "[杂鱼驱动] 内核驱动加载完成！\n");
	} else {
		//注册失败错误日志
		printk(KERN_ERR "[杂鱼驱动] 设备注册失败！错误码=%d\n", ret);
	}
	return ret;
}

/**
 * @brief 内核模块卸载退出函数
 */
void __exit driver_unload(void)
{
	printk(KERN_INFO "[杂鱼驱动] 驱动开始卸载...\n");
	//注销内核杂项设备
	misc_deregister(&misc);
	printk(KERN_INFO "[杂鱼驱动] 设备节点 /dev/%s 已注销\n", DEVICE_NAME);
	printk(KERN_INFO "[杂鱼驱动] 驱动已退出，再见！——樱花团队\n");
}

//指定模块加载、卸载入口
module_init(driver_entry);
module_exit(driver_unload);

//内核模块基础声明信息
MODULE_DESCRIPTION("杂鱼驱动 - 电报群:t.me/yhtd666");//模块功能描述
MODULE_LICENSE("GPL");//模块开源协议（Linux内核强制要求）
MODULE_AUTHOR("By:樱花团队-zako驱动");//模块作者信息
