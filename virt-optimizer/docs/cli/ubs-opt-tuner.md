# 概述

## 启动optimizer

```bash
ubs-opt-tuner start
```

> [!NOTE] 说明
>
> 将虚拟机采集的性能数据文件拷贝至物理机的 /var/ubs-opt/data/ 路径后，执行该命令，ubs-optimizer将分析数据并给出可配置优化项表格。

## 示例

将采集完成的虚拟机性能数据，从虚拟机拷贝到物理机时，执行以下操作获取可配置优化项：

```bash
ubs-opt-tuner start
```

回显的可配置优化项表格如下：

![img.png](../images/image-20253107.png "可配置优化项")
