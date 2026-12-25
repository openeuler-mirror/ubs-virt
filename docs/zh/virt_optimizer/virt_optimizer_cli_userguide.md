# UBS virt-optimizer命令行使用指南

## 启动optimizer

```bash
ubs-opt-tuner start
```

> [!NOTE] 说明
>
> 将虚拟机性能数据拷贝到物理机对应路径后，执行该命令，ubs-optimizer会给出可配置优化项表格。

## 示例

将采集完成的虚拟机性能数据，从虚拟机拷贝到物理机时，执行以下操作获取可配置优化项：

```bash
ubs-opt-tuner start
```

回显的可配置优化项表格如下：

![img.png](./images/image-20253107.png "可配置优化项")

## 启动optimizer采集的服务

```bash
ubs-opt start_ebpf
```

> [!NOTE] 说明
>
> 执行该命令后，ubs-optimizer会根据配置项，周期性采集虚拟机的性能数据，输出到`/var/ubs-opt/data/data.json`。

## 停止optimizer的服务

```bash
ubs-opt stop_ebpf
```

> [!NOTE] 说明
>
> 执行该命令后，ubs-optimizer将停止采集虚拟机性能数据。

## 重新加载采集配置

```bash
ubs-opt reload_ebpf
```

> [!NOTE] 说明
>
> 修改 `/usr/local/sbin/ubs-optimizer/config.json` 后，在采集进程运行期间执行该命令可重新加载配置。
> 如果采集进程未运行或信号发送失败，命令会返回失败。

## 示例

1. 虚拟机内安装ubs-optimizer的组件完成后，执行以下命令启动ubs-optimizer服务。

    ```bash
    ubs-opt start_ebpf
    ```

2. 查看/var/ubs-opt/data/data.json：

    ![img.png](./images/image-20253108.png "data.json")

3. 采集完成后，执行以下命令停止ubs-optimizer服务。

    ```bash
    ubs-opt stop_ebpf
    ```
