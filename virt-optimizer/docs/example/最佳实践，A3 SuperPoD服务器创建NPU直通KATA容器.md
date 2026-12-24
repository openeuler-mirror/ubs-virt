# 最佳实践：A3 SuperPoD 服务器创建 NPU 直通 Kata 容器

在 A3 SuperPoD 环境中，通过 mdev 方式将 1、2、4、8 张 NPU 分别直通至 Kata 容器，并通过 `npu-smi info` 查看 NPU 设备识别及上卡状态。

## 1. 验证环境

| 项目 | 环境或版本 |
| --- | --- |
| 硬件 | A3 SuperPoD 服务器，8 张 NPU，每张卡包含 2 个 Chip |
| 宿主机操作系统 | openEuler 24.03 LTS SP2 |
| 宿主机内核 | Linux 6.6，已适配 mdev |
| 虚拟化软件 | Kata、containerd 1.7.5、QEMU 9.1.2 |
| QEMU 补丁 | 高位 PCIe MMIO 窗口扩容补丁 |
| HDK 驱动 | 26.3.rc1.b020 |
| 容器镜像 | vLLM-Ascend |
| 镜像拉取方式 | Guest Pull |
| Kata VM 规格 | 8 vCPU、16 GiB 内存 |
| NPU 切分方式 | 固定模板，1:1 切分 |

## 2. 前置条件

- 已完成宿主机操作系统、mdev 适配内核及虚拟化软件安装。
- 已完成 HDK 驱动安装，所有 NPU 正常上线。
- 已使用固定模板完成目标 NPU 的 1:1 切分，每个 Chip 对应一个 mdev 设备。
- 已完成 Kata VM 内核、RAW 磁盘、NPU 驱动及 Guest Pull 配置。
- 已准备容器镜像、本地镜像仓库及 `npu-cni` 网络，Kata VM 具备访问镜像仓库的条件。
- 当前没有其他虚拟机或业务占用本次需要使用的 Guest 磁盘、网络及 NPU 设备。

以上前置条件，请参考对应服务器产品（A3 SuperPoD、Atlas 800I、Atlas 800T）的虚拟化指导及 Kata 软件安装指导完成。

本指导以单个 Kata VM 独占 Guest 磁盘及测试网络的方式，依次介绍单卡、双卡、四卡和八卡 NPU 直通容器的创建及使用方法。

## 3. 环境检查

以下操作均在物理宿主机执行。

### 3.1 设置公共变量

为方便后续 Kata 容器管理，将常用的软件路径、镜像地址及网络参数统一保存至 Shell 配置文件，并在登录宿主机时自动加载。

#### （1）查看 Kata VM 网络地址

```bash
ip netns exec npu-cni ip -4 addr show dev veth-guest
```

回显示例：

```text
2: veth-guest@if9: <BROADCAST,MULTICAST,UP,LOWER_UP>
    inet 192.168.123.251/24 scope global veth-guest
```

在本指导采用的网络配置方式下，`veth-guest` 接口配置的 IPv4 地址即为 Kata VM 使用的 IP 地址。

不同环境的 Kata VM IP 地址可能不同，请根据实际查询结果设置后续的 `VM_IP` 变量。

#### （2）创建 Kata 公共变量配置文件

```bash
cat > /root/kata-env.sh <<'EOF'
# containerd 客户端工具路径
CTR=/opt/containerd-kata/bin/ctr

# containerd 服务 Socket 路径
S=/var/run/containerd-kata/containerd.sock

# Kata 配置文件路径
CONF=/etc/kata-containers/runtime-rs/configuration.toml

# 容器镜像地址
IMG=192.168.123.1:5000/atlas_inference/vllm-ascend:nightly-ci-releases-v0.30.0-a3-openeuler-cann9.2.0_20261025172600-20261028-r50

# Kata VM 的 IP 地址，根据实际网络配置修改
VM_IP=192.168.123.251

# 从 Kata 配置文件中获取 Guest RAW 磁盘路径
RAW=$(awk -F '"' '/^image[[:space:]]*=/{print $2; exit}' "$CONF")
EOF
```

变量说明：

| 变量 | 含义 |
| --- | --- |
| CTR | containerd 客户端工具路径，用于创建、查看、进入及删除容器 |
| S | containerd 服务 Socket 路径，用于指定 ctr 连接的 containerd 服务 |
| CONF | Kata Runtime 配置文件路径 |
| IMG | 创建 Kata 容器使用的镜像地址 |
| VM_IP | Kata VM 的 IP 地址，用于 SSH 登录虚拟机 |
| RAW | Kata VM 根文件系统镜像路径，从 Kata 配置文件中自动获取 |

**注意：上述软件路径、镜像地址及 IP 地址均为参考环境配置，请根据 Kata 软件安装指导及当前环境进行修改，不可直接照搬其他环境的配置。**

如果 `/root/kata-env.sh` 已经存在且完成配置，无需重复创建，可直接修改已有文件。

#### （3）配置 Bash 自动加载公共变量

配置 Bash 交互式终端自动加载公共变量：

```bash
grep -Fxq 'source /root/kata-env.sh' /root/.bashrc || \
    echo 'source /root/kata-env.sh' >> /root/.bashrc
```

配置 Bash 登录终端自动加载公共变量：

```bash
if [ -f /root/.bash_profile ]; then
    PROFILE=/root/.bash_profile
elif [ -f /root/.bash_login ]; then
    PROFILE=/root/.bash_login
elif [ -f /root/.profile ]; then
    PROFILE=/root/.profile
else
    PROFILE=/root/.bash_profile
    touch "$PROFILE"
fi

grep -Fxq 'source /root/kata-env.sh' "$PROFILE" || \
    echo 'source /root/kata-env.sh' >> "$PROFILE"
```

上述配置使 root 用户重新通过 SSH 登录物理宿主机时，能够自动加载 Kata 公共变量。

#### （4）在当前 Shell 中加载公共变量

```bash
source /root/kata-env.sh
```

#### （5）查看公共变量

```bash
echo "CTR=$CTR"
echo "S=$S"
echo "CONF=$CONF"
echo "IMG=$IMG"
echo "VM_IP=$VM_IP"
echo "RAW=$RAW"
```

回显示例（省略部分镜像 Tag）：

```text
CTR=/opt/containerd-kata/bin/ctr
S=/var/run/containerd-kata/containerd.sock
CONF=/etc/kata-containers/runtime-rs/configuration.toml
IMG=192.168.123.1:5000/atlas_inference/vllm-ascend:...
VM_IP=192.168.123.251
RAW=/home/kata-npu/rootfs-ps.raw
```

确认各变量均已正确设置。当前环境使用的 Guest RAW 磁盘为 `/home/kata-npu/rootfs-ps.raw`；`RAW` 仍从实际生效的 Kata 配置文件 `image` 项读取，如与当前磁盘路径不一致，应先核实并修正配置。

后续重新登录物理宿主机时，公共变量将根据 Bash 登录配置自动加载。如果变量未自动加载，可手动执行：

```bash
source /root/kata-env.sh
```

如需修改公共变量，执行：

```bash
vi /root/kata-env.sh
```

修改完成后重新加载：

```bash
source /root/kata-env.sh
```

说明：

- 公共变量仅适用于当前物理宿主机的 root 用户。
- 宿主机中的 Shell 变量不会自动传递至 Kata VM 或 Kata 容器。
- 容器名称、直通卡数及 VFIO 设备参数需要根据本次操作单独设置，避免误用其他容器的配置。

### 3.2 查看物理 NPU

在物理宿主机执行：

```bash
npu-smi info
```

查看物理 NPU 的设备数量、健康状态及业务占用情况。

回显示例：

```text
+------------------------------------------------------------------------------------------------------------------+
| npu-smi 26.3.rc1.b020                       Version: 26.3.rc1.b020                                               |
+---------------------------+---------------+----------------------------------------------------------------------+
| NPU   Name                | Health        | Power(W)             Temp(C)                 Hugepages-Usage(page)   |
| Chip  Phy-ID              | Bus-Id        | AICore(%)            Memory-Usage(MB)        HBM-Usage(MB)           |
+===========================+===============+======================================================================+
| 0     Ascend910           | OK            | 161.8                50                      0    / 0                |
| 0     0                   | 0000:9D:00.0  | 0                    0    / 0                2896 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 0     Ascend910           | OK            | -                    51                      0    / 0                |
| 1     1                   | 0000:9F:00.0  | 0                    0    / 0                2870 / 65536            |
+===========================+===============+======================================================================+
| 1     Ascend910           | OK            | 180.2                53                      0    / 0                |
| 0     2                   | 0000:99:00.0  | 0                    0    / 0                2891 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 1     Ascend910           | OK            | -                    51                      0    / 0                |
| 1     3                   | 0000:9B:00.0  | 0                    0    / 0                2868 / 65536            |
+===========================+===============+======================================================================+
| 2     Ascend910           | OK            | 171.0                50                      0    / 0                |
| 0     4                   | 0000:95:00.0  | 0                    0    / 0                2888 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 2     Ascend910           | OK            | -                    51                      0    / 0                |
| 1     5                   | 0000:97:00.0  | 0                    0    / 0                2868 / 65536            |
+===========================+===============+======================================================================+
| 3     Ascend910           | OK            | 184.6                51                      0    / 0                |
| 0     6                   | 0000:91:00.0  | 0                    0    / 0                2898 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 3     Ascend910           | OK            | -                    52                      0    / 0                |
| 1     7                   | 0000:93:00.0  | 0                    0    / 0                2856 / 65536            |
+===========================+===============+======================================================================+
| 4     Ascend910           | OK            | 174.1                52                      0    / 0                |
| 0     8                   | 0000:8D:00.0  | 0                    0    / 0                2898 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 4     Ascend910           | OK            | -                    51                      0    / 0                |
| 1     9                   | 0000:8F:00.0  | 0                    0    / 0                2856 / 65536            |
+===========================+===============+======================================================================+
| 5     Ascend910           | OK            | 169.8                51                      0    / 0                |
| 0     10                  | 0000:89:00.0  | 0                    0    / 0                2898 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 5     Ascend910           | OK            | -                    51                      0    / 0                2856 / 65536            |
| 1     11                  | 0000:8B:00.0  | 0                    0    / 0                2856 / 65536            |
+===========================+===============+======================================================================+
| 6     Ascend910           | OK            | 171.9                52                      0    / 0                |
| 0     12                  | 0000:85:00.0  | 0                    0    / 0                2888 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 6     Ascend910           | OK            | -                    50                      0    / 0                2868 / 65536            |
| 1     13                  | 0000:87:00.0  | 0                    0    / 0                2868 / 65536            |
+===========================+===============+======================================================================+
| 7     Ascend910           | OK            | 172.3                51                      0    / 0                |
| 0     14                  | 0000:81:00.0  | 0                    0    / 0                2898 / 65536            |
+------------------------------------------------------------------------------------------------------------------+
| 7     Ascend910           | OK            | -                    52                      0    / 0                |
| 1     15                  | 0000:83:00.0  | 0                    0    / 0                2856 / 65536            |
+===========================+===============+======================================================================+
+---------------------------+---------------+----------------------------------------------------------------------+
| NPU     Chip              | Process id    | Process name       | Process memory(MB)    | Process id in container |
+===========================+===============+======================================================================+
| No running processes found in NPU 0                                                                              |
+===========================+===============+======================================================================+
| No running processes found in NPU 1                                                                              |
+===========================+===============+======================================================================+
| No running processes found in NPU 2                                                                              |
+===========================+===============+======================================================================+
| No running processes found in NPU 3                                                                              |
+===========================+===============+======================================================================+
| No running processes found in NPU 4                                                                              |
+===========================+===============+======================================================================+
| No running processes found in NPU 5                                                                              |
+===========================+===============+======================================================================+
| No running processes found in NPU 6                                                                              |
+===========================+===============+======================================================================+
| No running processes found in NPU 7                                                                              |
+===========================+===============+======================================================================+
```

上述回显表示物理宿主机已识别到 8 张 NPU，共包含 16 个 Chip，所有 Chip 的 Health 均为 OK，且当前未发现 NPU 业务进程。

根据实际回显记录目标 NPU ID、Chip ID 和 Bus-Id。

PCI 地址用于标识 PCIe 总线上的设备功能，完整格式为 `domain:bus:device.function`（域:总线:设备.功能）。其中 BDF 是 Bus、Device、Function 的缩写，带上域号后可在当前宿主机内完整定位一个 PCI 功能。例如 `0000:9d:00.0` 中，`0000` 为域号、`9d` 为总线号、`00` 为设备号、`0` 为功能号，各字段按十六进制表示。

`npu-smi info` 中的 Bus-Id 就是该 Chip 的完整 PCI 地址。下面以参考环境中的 NPU 0 为例，一步一步找到它在 Linux 中对应的设备目录。以下命令均在物理宿主机执行，只查询信息，不修改设备。

**（1）查看目标 Chip 的 Bus-Id。**

```bash
npu-smi info
```

在回显中找到准备使用的 NPU 和 Chip，记录同一条 Chip 记录中的 Bus-Id。例如，前面的参考回显中：

| 目标设备 | Bus-Id |
| --- | --- |
| NPU 0，Chip 0 | 0000:9D:00.0 |
| NPU 0，Chip 1 | 0000:9F:00.0 |

要查询 Chip 0，就使用 `0000:9D:00.0`；要查询 Chip 1，就使用 `0000:9F:00.0`。实际操作时，使用自己宿主机的回显，不直接照搬这里的地址。

**（2）把地址中的大写字母改成小写，找到设备目录。**

Linux 将 PCI 设备目录统一放在 `/sys/bus/pci/devices/` 下，目录名使用小写 PCI 地址。例如：

| npu-smi 显示的 Bus-Id | 小写 PCI 地址 | 对应的设备目录 |
| --- | --- | --- |
| 0000:9D:00.0 | 0000:9d:00.0 | /sys/bus/pci/devices/0000:9d:00.0 |
| 0000:9F:00.0 | 0000:9f:00.0 | /sys/bus/pci/devices/0000:9f:00.0 |
| 0000:9B:00.0 | 0000:9b:00.0 | /sys/bus/pci/devices/0000:9b:00.0 |
| 0000:99:00.0 | 0000:99:00.0 | /sys/bus/pci/devices/0000:99:00.0 |

将 PCI 地址中所有大写十六进制字母 `A`～`F` 改成对应的小写字母 `a`～`f`，数字及冒号、点号保持不变。例如，`0000:9B:00.0` 应改为 `0000:9b:00.0`。如果地址中没有大写字母，就不需要转换，例如 `0000:99:00.0` 和 `0000:9b:00.0` 均保持原样。

**（3）检查这个设备目录是否存在。**

以 NPU 0、Chip 0 为例，执行：

```bash
ls -d /sys/bus/pci/devices/0000:9d:00.0
```

`ls` 用于查看文件或目录，`-d` 表示只显示目录本身，不展开其中的内容。若目录存在，回显如下：

```text
/sys/bus/pci/devices/0000:9d:00.0
```

这表示 Linux 中存在该 PCI 设备目录。结合第（1）步的 Bus-Id，就能确认该目录对应参考环境中的 NPU 0、Chip 0。

如果要检查同一张 NPU 的 Chip 1，将命令末尾的地址换成它的小写 PCI 地址：

```bash
ls -d /sys/bus/pci/devices/0000:9f:00.0
```

若提示 `No such file or directory`（没有那个文件或目录），先检查地址是否抄写正确、字母是否已改成小写，再重新查看 `npu-smi info`，确认目标 Chip 仍能被识别。

参考环境中的 PCI 地址对应关系如下：

| NPU ID | Chip 0 PCI 地址 | Chip 1 PCI 地址 |
| --- | --- | --- |
| 0 | 0000:9d:00.0 | 0000:9f:00.0 |
| 1 | 0000:99:00.0 | 0000:9b:00.0 |
| 2 | 0000:95:00.0 | 0000:97:00.0 |
| 3 | 0000:91:00.0 | 0000:93:00.0 |
| 4 | 0000:8d:00.0 | 0000:8f:00.0 |
| 5 | 0000:89:00.0 | 0000:8b:00.0 |
| 6 | 0000:85:00.0 | 0000:87:00.0 |
| 7 | 0000:81:00.0 | 0000:83:00.0 |

> [!NOTE] 说明
>
> - PCI 地址以当前宿主机的实际查询结果为准，表格不能代替现场查询。
> - BDF 中十六进制字母的大小写不改变地址数值，例如 `0000:9D:00.0` 与 `0000:9d:00.0` 表示同一个 PCI 地址；但 Linux sysfs 路径区分大小写，PCI 设备目录使用小写地址，访问时必须匹配实际目录名。例如，Bus-Id 中的 `9D` 对应设备目录名中的 `9d`。

### 3.3 检查 Kata 配置

在物理宿主机执行以下命令，查看 NPU 直通场景相关的 Kata 配置。

```bash
grep -E '^[[:space:]]*(shared_fs|cold_plug_vfio|pcie_root_port|experimental)[[:space:]]*=' "$CONF"
```

本指导采用以下配置：

```toml
shared_fs = "none"
cold_plug_vfio = "no-port"
pcie_root_port = 16
experimental = ["force_guest_pull"]
```

配置项说明：

| 配置项 | 配置值 | 说明 |
| --- | --- | --- |
| shared_fs | none | 不使用宿主机与 Kata VM 之间的共享文件系统 |
| cold_plug_vfio | no-port | VFIO 设备冷插拔端口配置策略 |
| pcie_root_port | 16 | 配置 16 个 PCIe Root Port，适配本指导最大 16 个 Chip 的直通场景 |
| experimental | force_guest_pull | 强制在 Kata VM 内拉取容器镜像 |

其中，`shared_fs` 和 `force_guest_pull` 为本指导采用的 Guest Pull 模式相关配置。

`pcie_root_port` 用于配置 PCIe Root Port 数量，多卡直通还需要满足 PCIe MMIO 地址空间等要求。

如果相关配置不一致，请按照 Kata 软件安装指导修改实际生效的 Kata 配置文件。

### 3.4 检查运行环境

以下操作均在物理宿主机执行。

#### （1）设置待创建的容器名称

加载公共变量：

```bash
source /root/kata-env.sh
```

设置本次需要直通的 NPU 卡数及容器名称：

```bash
# 本次直通的 NPU 卡数，以单卡为例
CARDS=1

# 根据 NPU 卡数生成容器名称
N="kata-npu${CARDS}-test"
```

创建单卡、双卡、四卡和八卡直通容器时，分别将 `CARDS` 设置为 1、2、4、8。

查看本次容器创建参数：

```bash
echo "NPU 卡数：$CARDS"
echo "容器名称：$N"
```

以单卡直通为例，回显如下：

```text
NPU 卡数：1
容器名称：kata-npu1-test
```

后续环境检查、容器创建及资源清理均围绕该容器名称进行。

#### （2）查看容器运行任务

```bash
"$CTR" -a "$S" -n default tasks ls
```

回显示例：

```text
TASK    PID    STATUS
```

如果仅显示表头，表示当前 containerd 命名空间中不存在容器运行任务。

本指导采用单个 Kata VM 独占 Guest 磁盘及测试网络的方式。如果存在其他 Kata 任务，应先确认其资源占用情况，避免多个容器使用相同的磁盘、网络及 NPU 设备。

#### （3）查看 QEMU 进程

```bash
ps -ef | grep '[q]emu-system'
```

如果命令无回显，表示当前未发现 QEMU 虚拟机进程。

如果存在 QEMU 进程，应确认其是否与本次 Kata 容器使用的资源有关。

如果上一次 Kata VM 尚未完全退出，应等待其完成设备资源释放后再继续操作，不得提前复用其 Guest 磁盘及网络资源。

#### （4）查看 Guest 磁盘及占用情况

查看 Guest RAW 磁盘路径：

```bash
echo "$RAW"
```

查看磁盘文件：

```bash
ls -lh "$RAW"
```

回显示例：

```text
-rw-r--r--. 1 root root 40G Dec 1 01:06 /home/kata-npu/rootfs-ps.raw
```

其中，RAW 磁盘路径及文件大小以实际环境为准。

检查磁盘是否被进程占用：

```bash
fuser -v "$RAW"
```

如果命令无回显且未提示文件或权限错误，表示未发现进程占用该磁盘。

如果存在进程占用信息，应先确认并释放相关资源。

**注意：不得同时使用同一个可写 RAW 磁盘创建多个 Kata VM。**

#### （5）查看 Kata 网络

```bash
ip netns exec npu-cni ip -br addr
```

回显示例（省略 IPv6 地址）：

```text
lo               UNKNOWN    127.0.0.1/8
veth-guest@if9   UP         192.168.123.251/24
```

网络接口说明：

| 网络接口 | 说明 |
| --- | --- |
| lo | 本地回环接口，显示 UNKNOWN 属于正常情况 |
| veth-guest | Kata VM 网络连接使用的 veth 接口，应处于 UP 状态并配置 IPv4 地址 |
| tap0_kata | Kata Runtime 创建的 TAP 接口，容器创建前不应存在上一次运行遗留的 TAP 接口 |

其中，`veth-guest` 的 IPv4 地址以实际网络配置为准。

如果存在残留的 TAP 接口，回显可能如下：

```text
lo               UNKNOWN    127.0.0.1/8
veth-guest@if9   UP         192.168.123.251/24
tap0_kata        DOWN
```

确认该 TAP 接口为上一次 Kata 容器运行后残留，且当前没有其他虚拟机使用 `npu-cni` 网络后，执行以下命令删除残留接口：

```bash
ip -n npu-cni link del dev tap0_kata
```

如果 `tap0_kata` 不存在，则无需执行删除操作。

查看 `veth-guest` 的 TC 队列规则：

```bash
ip netns exec npu-cni tc qdisc show dev veth-guest
```

正常情况下，回显如下：

```text
qdisc noqueue 0: root refcnt 2
```

其中，`noqueue 0: root` 为默认队列，无需删除。

如果存在上一次 Kata 容器运行后残留的 ingress 队列，回显可能如下：

```text
qdisc noqueue 0: root refcnt 2
qdisc ingress ffff: parent ffff:fff1
```

确认该 ingress 队列为 Kata 容器运行后残留，且没有其他虚拟机使用该网络后，执行：

```bash
ip netns exec npu-cni tc qdisc del dev veth-guest ingress
```

如果存在由 Kata Runtime 创建的非默认 root 队列，且确认可以删除，执行：

```bash
ip netns exec npu-cni tc qdisc del dev veth-guest root
```

**注意：仅在对应残留队列存在时执行删除操作，不删除正常网络配置中的队列规则。默认的 `noqueue 0: root` 不需要删除。**

重新查看网络接口及 TC 队列：

```bash
ip netns exec npu-cni ip -br addr
```

```bash
ip netns exec npu-cni tc qdisc show dev veth-guest
```

回显示例：

```text
lo               UNKNOWN    127.0.0.1/8
veth-guest@if9   UP         192.168.123.251/24
```

```text
qdisc noqueue 0: root refcnt 2
```

上述回显表示当前环境仅保留 `lo` 和 `veth-guest` 基础网络接口，且 TC 队列已恢复为默认 noqueue 状态，可以继续后续操作。

#### （6）查看同名容器记录

```bash
"$CTR" -a "$S" -n default containers ls
```

回显示例（省略镜像地址）：

```text
CONTAINER              IMAGE           RUNTIME
npu-test               ...             io.containerd.kata.v2
vllm-npu1-npu0          ...             io.containerd.kata.v2
vllm-npu8               ...             io.containerd.kata.v2
```

Container 为容器配置记录，列表中存在记录并不表示对应容器正在运行。

创建 Kata 容器前，需要确认不存在与本次待创建容器名称相同的记录。

例如，本次创建的容器名称为 `kata-npu1-test`，如果列表中不存在该名称，则无需删除其他历史容器记录。

如果存在本次待创建容器的同名记录，在确认该记录属于可清理的历史容器，且对应 Task 和 QEMU 已退出后，执行：

```bash
"$CTR" -a "$S" -n default containers rm "$N"
```

重新查看容器记录：

```bash
"$CTR" -a "$S" -n default containers ls
```

确认本次待创建容器的同名记录已不存在。

#### （7）查看同名 Snapshot

查看 overlayfs Snapshot：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter overlayfs ls
```

回显示例（省略部分内容）：

```text
KEY                         PARENT          KIND
npu-test                    sha256:...      Active
vllm-npu8                   sha256:...      Active
sha256:...                  sha256:...      Committed
```

字段说明：

| 字段 | 含义 |
| --- | --- |
| KEY | Snapshot 名称 |
| PARENT | 父 Snapshot |
| KIND | Snapshot 类型 |
| Active | 可写快照，不代表容器正在运行 |
| Committed | 已提交的快照，例如容器镜像层 |

如果存在与本次待创建容器同名的残留 Snapshot，可能导致创建容器时报 `snapshot already exists` 错误。

例如，创建单卡直通容器时，KEY 列中不应存在 `kata-npu1-test`。

如果存在同名残留 Snapshot，在确认其未被其他容器使用且可以删除后，执行：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter overlayfs rm "$N"
```

查看 native Snapshot：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter native ls
```

回显示例：

```text
KEY PARENT KIND
```

如果仅显示表头，表示 native Snapshotter 中不存在快照，无需执行删除操作。

如果存在本次待创建容器的同名残留 Snapshot，且确认未被其他容器使用，则执行：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter native rm "$N"
```

重新查看 Snapshot：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter overlayfs ls
```

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter native ls
```

确认 KEY 列中不存在本次待创建容器的同名 Snapshot。

**注意：仅清理本次容器对应的同名残留 Snapshot，不删除其他容器的 Snapshot 或以 sha256 标识的镜像层 Snapshot。**

确认 Guest 磁盘无进程占用、相关网络资源已清理，且不存在同名 Container 和 Snapshot 后，即可创建 Kata 容器。

## 4. 创建 NPU 直通 Kata 容器

以下操作均在物理宿主机执行，并使用同一个 Bash 会话。

### 4.1 选择 NPU 直通规格

A3 SuperPoD 服务器每张 NPU 包含 2 个 Chip。在 1:1 vNPU 切分场景下，每个 Chip 对应一个用于直通的 mdev 设备。

本指导以以下四种 NPU 直通规格为例：

| 直通规格 | 目标 NPU ID | 容器名称 | VFIO 设备数量 | Chip 数量 |
| --- | --- | --- | ---: | ---: |
| 单卡 | 0 | kata-npu1-test | 2 | 2 |
| 双卡 | 0、1 | kata-npu2-test | 4 | 4 |
| 四卡 | 0、1、2、3 | kata-npu4-test | 8 | 8 |
| 八卡 | 0～7 | kata-npu8-test | 16 | 16 |

### 4.2 查看容器创建参数

加载宿主机公共变量：

```bash
source /root/kata-env.sh
```

本次容器的 `CARDS` 和 `N` 使用第 3.4 节中设置的参数。

查看本次容器创建参数：

```bash
echo "NPU 卡数：$CARDS"
echo "容器名称：$N"
echo "容器镜像：$IMG"
```

以单卡直通为例，回显如下（省略部分镜像 Tag）：

```text
NPU 卡数：1
容器名称：kata-npu1-test
容器镜像：192.168.123.1:5000/atlas_inference/vllm-ascend:...
```

参数说明：

| 参数 | 含义 |
| --- | --- |
| CARDS | 本次直通的 NPU 卡数 |
| N | 根据 NPU 卡数生成的容器名称 |
| IMG | 创建 Kata 容器使用的镜像地址 |

如果需要创建其他规格的 Kata 容器，或者重新登录宿主机后 `CARDS` 和 `N` 为空，请返回第 3.4 节重新设置容器创建参数，并完成对应的环境检查。

### 4.3 查询 mdev 与 VFIO 设备

（1）查看宿主机 NPU 信息。

```bash
npu-smi info
```

根据回显记录需要直通的 NPU ID、Chip ID 和 Bus-Id。

（2）查询 mdev 设备对应的 PCI 地址、VFIO 设备路径和 UUID。

```bash
for mdev in /sys/bus/mdev/devices/*; do
    path=$(readlink -e "$mdev") || continue
    parent=${path%/*}
    bdf=${parent##*/}

    group=$(readlink -e "$mdev/iommu_group") || continue
    vfio="/dev/vfio/${group##*/}"

    [[ -c "$vfio" ]] || continue

    printf '%-16s %-16s %s\n' \
        "$bdf" "$vfio" "${mdev##*/}"
done | sort
```

回显示例（省略 mdev UUID）：

```text
0000:9d:00.0     /dev/vfio/197    ...
0000:9f:00.0     /dev/vfio/206    ...
```

回显说明：

| 字段 | 含义 |
| --- | --- |
| 第一列 | 物理 NPU Chip 对应的 PCI 地址 |
| 第二列 | mdev 对应的 VFIO 设备路径 |
| 第三列 | mdev UUID |

根据物理 NPU 的 PCI 地址，从上述查询结果中找到对应的 VFIO 设备。

如果目标 Chip 未查询到对应的 VFIO 设备，请先检查该 Chip 的 mdev 切分状态及 VFIO 设备是否正常创建。

以下为参考环境中的设备对应关系：

| NPU ID | Chip 0 PCI 地址 | Chip 0 VFIO 设备 | Chip 1 PCI 地址 | Chip 1 VFIO 设备 |
| --- | --- | --- | --- | --- |
| 0 | 0000:9d:00.0 | /dev/vfio/197 | 0000:9f:00.0 | /dev/vfio/206 |
| 1 | 0000:99:00.0 | /dev/vfio/215 | 0000:9b:00.0 | /dev/vfio/224 |
| 2 | 0000:95:00.0 | /dev/vfio/233 | 0000:97:00.0 | /dev/vfio/242 |
| 3 | 0000:91:00.0 | /dev/vfio/251 | 0000:93:00.0 | /dev/vfio/260 |
| 4 | 0000:8d:00.0 | /dev/vfio/269 | 0000:8f:00.0 | /dev/vfio/278 |
| 5 | 0000:89:00.0 | /dev/vfio/287 | 0000:8b:00.0 | /dev/vfio/296 |
| 6 | 0000:85:00.0 | /dev/vfio/305 | 0000:87:00.0 | /dev/vfio/314 |
| 7 | 0000:81:00.0 | /dev/vfio/323 | 0000:83:00.0 | /dev/vfio/332 |

**注意：不同环境中的 PCI 地址和 VFIO Group 编号可能不同。以上对应关系仅供参考，实际操作时必须以当前宿主机查询结果为准。**

### 4.4 设置 VFIO 直通设备

（1）根据需要创建的 NPU 直通规格，选择以下其中一组命令执行，并将 VFIO Group 编号替换为实际查询到的编号。

**单卡直通：**

目标 NPU ID 为 0，共包含 2 个 Chip。

```bash
VFIO_GROUPS=(197 206)
```

**双卡直通：**

目标 NPU ID 为 0、1，共包含 4 个 Chip。

```bash
VFIO_GROUPS=(197 206 215 224)
```

**四卡直通：**

目标 NPU ID 为 0、1、2、3，共包含 8 个 Chip。

```bash
VFIO_GROUPS=(197 206 215 224 233 242 251 260)
```

**八卡直通：**

目标 NPU ID 为 0～7，共包含 16 个 Chip。

```bash
VFIO_GROUPS=(197 206 215 224 233 242 251 260 269 278 287 296 305 314 323 332)
```

以上四组参数仅选择一组执行，不需要依次执行全部命令。

（2）根据 VFIO Group 编号生成容器直通设备参数。

```bash
DEVICE_ARGS=()

for group in "${VFIO_GROUPS[@]}"; do
    DEVICE_ARGS+=(--device "/dev/vfio/$group")
done
```

其中：

- `VFIO_GROUPS` 为本次需要直通的 VFIO Group 编号数组。
- `DEVICE_ARGS` 用于保存创建 Kata 容器时需要传入的全部 VFIO 设备参数。
- `DEVICE_ARGS=()` 用于清空之前的设备参数，避免重复执行时累加旧设备。

（3）查看本次直通设备参数。

```bash
echo "${DEVICE_ARGS[@]}"
echo "VFIO 设备数量：${#VFIO_GROUPS[@]}"
```

以单卡直通为例，回显如下：

```text
--device /dev/vfio/197 --device /dev/vfio/206
VFIO 设备数量：2
```

每张 NPU 对应两个 VFIO 设备，因此单卡、双卡、四卡和八卡分别需要传入 2、4、8 和 16 个 VFIO 设备。

（4）查看目标 VFIO 设备文件。

```bash
for group in "${VFIO_GROUPS[@]}"; do
    ls -l "/dev/vfio/$group"
done
```

回显示例：

```text
crw------- 1 root root ... /dev/vfio/197
crw------- 1 root root ... /dev/vfio/206
```

上述回显中的设备权限及主次设备号以实际环境为准。

创建容器前，确认 VFIO 编号与目标 NPU 对应、设备文件存在、编号无重复，且设备数量为本次直通 NPU 卡数的 2 倍。

如果重新登录了物理宿主机，需要重新设置 `VFIO_GROUPS` 并生成 `DEVICE_ARGS`。

### 4.5 创建 Kata 容器

完成环境检查及直通设备参数配置后，执行以下命令创建 Kata 容器：

```bash
"$CTR" -a "$S" -n default run -d \
    --runtime io.containerd.kata.v2 \
    --with-ns network:/var/run/netns/npu-cni \
    "${DEVICE_ARGS[@]}" \
    --mount type=bind,src=/dev,dst=/dev,options=rbind:rw \
    --annotation "io.kubernetes.cri.image-name=$IMG" \
    "$IMG" "$N" sleep infinity
```

参数说明：

| 参数 | 含义 |
| --- | --- |
| -a "$S" | 指定 containerd 服务 Socket |
| -n default | 指定 containerd 命名空间 |
| run -d | 创建容器并在后台运行 |
| --runtime io.containerd.kata.v2 | 指定 Kata Runtime |
| --with-ns | 使用已创建的 npu-cni 网络命名空间 |
| DEVICE_ARGS | 指定需要直通的 VFIO 设备 |
| --mount | 将 Guest 中的 /dev 设备目录绑定至容器 |
| --annotation | 指定 Guest Pull 使用的容器镜像 |
| IMG | 容器镜像地址 |
| N | 容器名称 |
| sleep infinity | 保持容器持续运行 |

正常情况下，命令执行完成后返回 Shell，无错误信息。

首次创建容器时，需要在 Kata VM 内拉取并解包容器镜像，耗时与镜像大小及网络情况有关。

如果出现 `snapshot already exists` 错误，请参考第 3.4 节检查并清理本次容器对应的同名残留 Snapshot。

说明：本指导采用整个 `/dev` 目录绑定的方式，使容器能够访问 Guest 中的 NPU 设备节点。生产环境应根据实际安全要求限制容器的设备访问范围。

### 4.6 查看 Kata 容器状态

执行以下命令，查看 Kata 容器运行状态：

```bash
"$CTR" -a "$S" -n default tasks ls
```

以单卡直通为例，回显如下：

```text
TASK              PID       STATUS
kata-npu1-test    304271    RUNNING
```

回显说明：

| 字段 | 含义 |
| --- | --- |
| TASK | 容器名称 |
| PID | 容器运行任务对应的进程 ID |
| STATUS | 容器任务运行状态 |

当 STATUS 为 RUNNING 时，表示 Kata 容器已成功启动，可以继续进入 Kata VM 及容器查看 NPU 设备。

其中，PID 以实际运行结果为准。

Kata 容器处于 RUNNING 状态仅表示容器已启动，NPU 设备识别及上卡状态需要通过后续操作查看。

## 5. 在 Kata 容器中使用 NPU

### 5.1 登录 Kata 虚拟机

（1）在物理宿主机查看 Kata 网络配置。

```bash
ip netns exec npu-cni ip -4 addr show dev veth-guest
```

回显示例：

```text
2: veth-guest@if9: <BROADCAST,MULTICAST,UP,LOWER_UP>
    inet 192.168.123.251/24 scope global veth-guest
```

在本指导采用的网络配置方式下，`veth-guest` 接口配置的 IPv4 地址即为 Kata VM 使用的 IP 地址。

（2）查看公共变量中的 Kata VM IP 地址。

```bash
echo "$VM_IP"
```

回显示例：

```text
192.168.123.251
```

确认 `VM_IP` 与上一步查询到的 `veth-guest` IPv4 地址一致。

如果地址不一致，修改公共变量配置文件：

```bash
vi /root/kata-env.sh
```

将 `VM_IP` 修改为实际环境中的 Kata VM IP 地址，保存后重新加载：

```bash
source /root/kata-env.sh
```

**注意：不同环境的 Kata VM IP 地址可能不同，请根据 Kata 软件安装指导中的网络配置及实际查询结果设置，不可直接照搬示例地址。**

（3）检查宿主机与 Kata VM 的网络连通性。

```bash
ping -c 3 "$VM_IP"
```

回显示例：

```text
3 packets transmitted, 3 received, 0% packet loss
```

上述回显表示宿主机与 Kata VM 的 ICMP 网络连通正常。

如果网络不通，请检查 `VM_IP` 是否正确，以及 Kata 网络配置是否正常。

（4）通过 SSH 登录 Kata VM。

```bash
ssh root@"$VM_IP"
```

回显示例（省略部分系统信息）：

```text
Authorized users only. All activities may be monitored and reported.

Welcome to 6.6.0-98.0.0.103.oe2403sp2.aarch64

IP address: 192.168.123.251

[root@localhost ~]#
```

登录成功后，即可在 Kata VM 内执行相关操作。

### 5.2 查看 Kata 虚拟机内的 NPU 设备

在 Kata VM 内执行以下命令，查看 NPU 设备节点：

```bash
ls -l /dev/davinci*
```

以单卡直通为例，回显如下（省略部分字段）：

```text
crw-rw----  ...  /dev/davinci0
crw-rw----  ...  /dev/davinci1
crw-rw----  ...  /dev/davinci_manager
```

其中，`davinci0` 和 `davinci1` 为 NPU 计算设备节点，`davinci_manager` 为 NPU 管理设备节点。

Kata VM 启动后，NPU 驱动初始化及设备上线需要一定时间。如果暂时未出现对应的 davinci 设备节点，可稍后重新查询。

NPU 设备上线后，执行以下命令查看设备信息：

```bash
npu-smi info
```

以单卡直通为例，回显如下：

```text
+------------------------------------------------------------------------------------------------------------------+
| npu-smi 26.3.rc1.b020                       Version: 26.3.rc1.b020                                               |
+---------------------------+---------------+----------------------------------------------------------------------+
| NPU   Name                | Health        | Power(W)             Temp(C)                 Hugepages-Usage(page)   |
| Chip  Phy-ID              | Bus-Id        | AICore(%)            Memory-Usage(MB)        HBM-Usage(MB)           |
+===========================+===============+======================================================================+
| 0     Ascend910           | OK            | 161.8                51                      0    / 0                |
| 0     0                   | 0000:02:00.0  | 0                    0    / 0                170  / 62740            |
+------------------------------------------------------------------------------------------------------------------+
| 0     Ascend910           | OK            | -                    52                      0    / 0                |
| 1     1                   | 0000:03:00.0  | 0                    0    / 0                152  / 62748            |
+===========================+===============+======================================================================+
+---------------------------+---------------+----------------------------------------------------------------------+
| NPU     Chip              | Process id    | Process name       | Process memory(MB)    | Process id in container |
+===========================+===============+======================================================================+
| No running processes found in NPU 0                                                                              |
+===========================+===============+======================================================================+
```

上述回显表示 Kata VM 内已识别到 1 张 NPU，共包含 2 个 Chip，且设备 Health 均为 OK。

不同直通规格对应的设备数量如下：

| 直通规格 | NPU 数量 | Chip 数量 |
| --- | ---: | ---: |
| 单卡 | 1 | 2 |
| 双卡 | 2 | 4 |
| 四卡 | 4 | 8 |
| 八卡 | 8 | 16 |

说明：

- Health 为 OK 表示设备健康状态正常。
- Kata VM 内的 NPU ID 和 PCI 地址可能重新枚举，与物理宿主机中的编号和地址不完全一致。
- 如果 NPU 长时间未上线或 Health 状态异常，应先检查 Guest 内的 NPU 驱动及设备直通情况。

确认 Kata VM 内的 NPU 设备正常识别后，继续配置容器内的 NPU 用户态驱动。

### 5.3 配置容器 NPU 用户态驱动

本指导使用 Guest Pull 方式创建 Kata 容器。

如果容器镜像中未包含 NPU 用户态驱动及 `npu-smi` 工具，需要将 Kata VM 中的相关文件复制到容器根文件系统中。

以下操作均在 Kata VM 内执行。

（1）设置容器名称及容器根文件系统路径。

```bash
# 本次创建的容器名称，以单卡为例
N=kata-npu1-test

# 容器根文件系统路径
R="/run/kata-containers/$N/rootfs"
```

不同直通规格对应的容器名称如下：

| 直通规格 | 容器名称 |
| --- | --- |
| 单卡 | kata-npu1-test |
| 双卡 | kata-npu2-test |
| 四卡 | kata-npu4-test |
| 八卡 | kata-npu8-test |

注意：此处 `N` 必须与物理宿主机创建的容器名称一致。宿主机中定义的 Shell 变量不会自动传递至 Kata VM，因此需要在 Kata VM 内重新设置。

（2）查看容器根文件系统挂载状态。

```bash
findmnt "$R"
```

以单卡直通为例，回显如下（省略部分挂载参数）：

```text
TARGET                                    SOURCE   FSTYPE   OPTIONS
/run/kata-containers/kata-npu1-test/rootfs   overlay  overlay  rw,...
```

其中，overlay 表示容器采用 Overlay 文件系统，rw 表示该文件系统可读写。

如果命令无回显，请检查容器名称及 rootfs 挂载状态，不要直接执行后续文件复制操作。

（3）复制 NPU 用户态驱动及工具。

```bash
# 创建容器内的目标目录
mkdir -p "$R/usr/local/Ascend/"
mkdir -p "$R/usr/local/sbin/"

# 复制 NPU 驱动目录
cp -a /usr/local/Ascend/driver "$R/usr/local/Ascend/"

# 复制 NPU 管理工具
cp -a /usr/local/sbin/npu-smi "$R/usr/local/sbin/"

# 复制驱动安装信息
cp -a /etc/ascend_install.info "$R/etc/"

# 同步文件系统数据
sync
```

文件说明：

| 文件或目录 | 用途 |
| --- | --- |
| /usr/local/Ascend/driver | NPU 驱动相关文件及用户态动态库 |
| /usr/local/sbin/npu-smi | NPU 管理及设备信息查询工具 |
| /etc/ascend_install.info | Ascend 驱动安装信息 |

（4）查看文件复制结果。

```bash
ls -ld "$R/usr/local/Ascend/driver"
ls -l "$R/usr/local/sbin/npu-smi"
ls -l "$R/etc/ascend_install.info"
```

确认上述目录及文件均存在，且复制过程中无错误信息。

由于容器根文件系统已挂载，复制完成后相关文件可直接在容器内使用，无需重启 Kata VM 或 Kata 容器。

说明：上述操作用于补充当前容器中的驱动文件。重新创建容器后，如果新容器镜像仍然缺少相关文件，需要再次执行本节操作。

（5）退出 Kata VM，返回物理宿主机。

```bash
exit
```

回显示例：

```text
logout
Connection to 192.168.123.251 closed.
[root@localhost ~]#
```

此时已返回物理宿主机，可以继续执行 containerd 容器管理命令。

### 5.4 进入 Kata 容器

以下操作均在物理宿主机执行。

（1）加载公共变量。

```bash
source /root/kata-env.sh
```

（2）查看已创建的 Kata 容器。

```bash
"$CTR" -a "$S" -n default tasks ls
```

以单卡直通为例，回显如下：

```text
TASK              PID       STATUS
kata-npu1-test    304271    RUNNING
```

（3）设置需要进入的容器名称。

```bash
# 容器名称，以单卡直通为例，根据实际情况修改
N=kata-npu1-test
```

双卡、四卡和八卡直通容器分别设置为 `kata-npu2-test`、`kata-npu4-test`、`kata-npu8-test`。

容器名称以 `tasks ls` 的实际查询结果为准。

（4）进入 Kata 容器。

```bash
"$CTR" -a "$S" -n default tasks exec \
    --exec-id "shell-$(date +%s%N)" \
    -t "$N" /bin/bash
```

参数说明：

| 参数 | 含义 |
| --- | --- |
| tasks exec | 在运行中的容器内执行命令 |
| --exec-id | 为本次执行操作生成唯一 ID |
| -t | 分配交互式终端 |
| N | 已创建的 Kata 容器名称 |
| /bin/bash | 启动容器内的 Bash 终端 |

进入容器后的回显示例：

```text
Welcome to 6.6.0-98.0.0.103.oe2403sp2.aarch64

System information as of time: Tue Dec 1 14:03:14 UTC 2026

System load:    1.00
Memory used:    5.0%
Swap used:      0.0%
Usage On:       91%
Users online:   0

[root@localhost workspace]#
```

此时已进入 Kata 容器，可以执行 NPU 设备查询及相关业务操作。

### 5.5 查看 Kata 容器内的 NPU 设备

在 Kata 容器内执行以下命令，查看 NPU 设备节点：

```bash
ls -l /dev/davinci*
```

以单卡直通为例，回显如下（省略部分字段）：

```text
crw-rw----  ...  /dev/davinci0
crw-rw----  ...  /dev/davinci1
crw-rw----  ...  /dev/davinci_manager
```

其中，`davinci0` 和 `davinci1` 为 NPU 计算设备节点，`davinci_manager` 为 NPU 管理设备节点。

执行以下命令，查看 NPU 设备信息：

```bash
npu-smi info
```

以单卡直通为例，回显如下：

```text
+------------------------------------------------------------------------------------------------------------------+
| npu-smi 26.3.rc1.b020                       Version: 26.3.rc1.b020                                               |
+---------------------------+---------------+----------------------------------------------------------------------+
| NPU   Name                | Health        | Power(W)             Temp(C)                 Hugepages-Usage(page)   |
| Chip  Phy-ID              | Bus-Id        | AICore(%)            Memory-Usage(MB)        HBM-Usage(MB)           |
+===========================+===============+======================================================================+
| 0     Ascend910           | OK            | 160.7                49                      0    / 0                |
| 0     0                   | 0000:02:00.0  | 0                    0    / 0                170  / 62740            |
+------------------------------------------------------------------------------------------------------------------+
| 0     Ascend910           | OK            | -                    50                      0    / 0                |
| 1     1                   | 0000:03:00.0  | 0                    0    / 0                152  / 62748            |
+===========================+===============+======================================================================+
+---------------------------+---------------+----------------------------------------------------------------------+
| NPU     Chip              | Process id    | Process name       | Process memory(MB)    | Process id in container |
+===========================+===============+======================================================================+
| No running processes found in NPU 0                                                                              |
+===========================+===============+======================================================================+
```

不同直通规格下，容器内对应的 NPU 设备数量如下：

| 直通规格 | NPU 数量 | Chip 数量 |
| --- | ---: | ---: |
| 单卡 | 1 | 2 |
| 双卡 | 2 | 4 |
| 四卡 | 4 | 8 |
| 八卡 | 8 | 16 |

当容器内 `npu-smi info` 能够正常显示对应数量的 NPU 设备，且所有 Chip 的 Health 均为 OK 时，表示 NPU 已正常直通至 Kata 容器，设备识别及上卡状态正常。

说明：设备正常识别及上卡不代表 NPU 算力业务或多卡通信功能已经验证，相关功能需结合实际业务进一步确认。

## 6. 关闭 Kata 容器及清理资源

### 6.1 退出 Kata 容器

在 Kata 容器内执行：

```bash
exit
```

回显示例：

```text
[root@localhost workspace]# exit
exit
[root@localhost ~]#
```

执行完成后返回物理宿主机。

说明：`exit` 仅退出当前容器交互终端，不会关闭 Kata 容器及 Kata VM。

### 6.2 关闭 Kata 虚拟机

（1）在物理宿主机通过 SSH 登录 Kata VM。

```bash
ssh root@"$VM_IP"
```

其中，`VM_IP` 为第 3.1 节设置的公共变量，具体 IP 地址以实际网络配置为准。

（2）查看当前系统的根文件系统。

```bash
findmnt /
```

回显示例（省略部分挂载参数）：

```text
TARGET  SOURCE    FSTYPE  OPTIONS
/       /dev/vda  ext4    rw,...
```

执行关机前，务必确认当前登录的是本次创建的 Kata VM，而不是物理宿主机。

（3）正常关闭 Kata VM。

```bash
sync
systemd-run --on-active=10s --timer-property=AccuracySec=1s /usr/bin/systemctl poweroff
exit
```

`sync` 用于将文件系统缓存数据同步至磁盘，`systemctl poweroff` 用于正常关闭虚拟机。

执行后，SSH 连接退出并返回物理宿主机。

### 6.3 查看 Kata 虚拟机退出状态

Kata VM 开始关机后，在物理宿主机查看虚拟机退出状态。

如果原 SSH 会话未自动断开，可以重新打开一个物理宿主机 SSH 终端，执行以下操作。

#### （1）加载公共变量及设置容器名称

```bash
# 加载 Kata 公共变量
source /root/kata-env.sh

# 本次关闭的容器名称，以单卡为例，根据实际情况修改
N=kata-npu1-test
```

查看本次需要清理的容器名称：

```bash
echo "容器名称：$N"
```

回显示例：

```text
容器名称：kata-npu1-test
```

确认容器名称与本次关闭的 Kata VM 一致，再进行后续操作。

#### （2）查看 QEMU 进程

```bash
ps -eo pid,ppid,stat,wchan:40,cmd | grep '[q]emu-system'
```

在本指导采用的独占测试环境中，如果命令无回显，表示未发现 QEMU 虚拟机进程。

如果本次 Kata VM 对应的 QEMU 进程仍然存在，说明虚拟机可能尚未完成关机或设备资源释放。

如果 QEMU 进程处于 D 状态，可能正在等待内核或 NPU 驱动完成相关操作。

应等待 QEMU 正常退出，不要强制杀死 QEMU 进程。

#### （3）查看容器运行任务

```bash
"$CTR" -a "$S" -n default tasks ls
```

回显示例：

```text
TASK    PID    STATUS
```

仅显示表头，表示当前命名空间中已不存在容器运行任务。

如果仍存在本次容器对应的 Task，按照第 6.4 节进行处理。

确认本次 QEMU 进程已退出后，即可继续清理容器记录、Snapshot 及残留网络资源。Guest 磁盘检查统一在第 6.7 节执行。

### 6.4 清理 Task 及 Container

以下操作均在物理宿主机执行。

使用第 6.3 节中设置的容器名称 `N`。

（1）查看容器运行任务。

```bash
"$CTR" -a "$S" -n default tasks ls
```

如果列表中已不存在本次容器对应的 Task，则无需执行删除操作。

如果本次 Task 仍处于 STOPPED 状态，且已确认 QEMU 完全退出，执行：

```bash
"$CTR" -a "$S" -n default tasks rm "$N"
```

重新查看任务列表：

```bash
"$CTR" -a "$S" -n default tasks ls
```

回显示例：

```text
TASK    PID    STATUS
```

说明：部分环境中，Kata VM 关闭后，Runtime 可能已经清理了对应的 Task。

如果删除时返回 `not found`，应重新查看任务列表，确认对应 Task 是否已经不存在。

如果 Task 仍然存在，应先定位问题，不要直接清理后续资源。

（2）查看容器记录。

```bash
"$CTR" -a "$S" -n default containers ls
```

回显示例（省略镜像地址）：

```text
CONTAINER          IMAGE     RUNTIME
kata-npu1-test     ...       io.containerd.kata.v2
```

Task 表示容器运行实例，Container 表示容器配置记录。因此，即使 Kata VM 已关闭，Container 记录仍可能存在。

如果列表中仍存在本次创建的容器记录，执行：

```bash
"$CTR" -a "$S" -n default containers rm "$N"
```

如果对应记录已不存在，则跳过删除操作。

重新查看容器记录：

```bash
"$CTR" -a "$S" -n default containers ls
```

确认列表中不再存在本次创建的容器名称。

仅删除本次创建的容器记录，无需删除其他历史容器。

### 6.5 清理残留 Snapshot

Snapshot 为 containerd 管理的容器文件系统快照。

容器关闭后，可能存在未清理的同名 Snapshot，导致再次创建同名容器时出现 `snapshot already exists` 错误。

（1）查看 overlayfs Snapshot。

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter overlayfs ls
```

回显示例（省略部分内容）：

```text
KEY                 PARENT         KIND
kata-npu1-test      sha256:...      Active
sha256:...          sha256:...      Committed
```

回显说明：

| 字段 | 含义 |
| --- | --- |
| KEY | Snapshot 名称 |
| PARENT | 父 Snapshot |
| KIND | Snapshot 类型 |
| Active | 可写快照，不代表容器正在运行 |
| Committed | 已提交的快照，例如容器镜像层 |

查询本次容器对应的 Snapshot：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter overlayfs ls | \
    awk -v n="$N" '$1 == n'
```

如果存在同名残留 Snapshot，回显可能如下：

```text
kata-npu1-test    sha256:...    Active
```

确认该 Snapshot 未被其他容器使用后，执行：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter overlayfs rm "$N"
```

如果查询命令正常执行且无回显，则无需删除。

（2）查看 native Snapshot。

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter native ls
```

回显示例：

```text
KEY PARENT KIND
```

如果仅显示表头，表示 native Snapshotter 中不存在快照。

查询本次容器对应的 Snapshot：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter native ls | \
    awk -v n="$N" '$1 == n'
```

如果存在同名 Snapshot，且确认未被其他容器使用，执行：

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter native rm "$N"
```

如果查询命令正常执行且无回显，则无需删除。

（3）重新查看本次容器对应的 Snapshot。

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter overlayfs ls | \
    awk -v n="$N" '$1 == n'
```

```bash
"$CTR" -a "$S" -n default snapshots --snapshotter native ls | \
    awk -v n="$N" '$1 == n'
```

如果两条查询命令均正常执行且无回显，表示本次容器的同名 Snapshot 已不存在。

如果查询过程中出现 containerd 连接失败或其他错误，应先处理相关异常，不应将无查询结果直接视为 Snapshot 已清理。

**注意：仅清理本次容器对应的 Snapshot，不删除其他容器的 Snapshot，也不删除以 sha256 标识的镜像层 Snapshot。**

### 6.6 清理残留网络

确认没有其他 Kata VM 使用 `npu-cni` 网络后，执行以下操作。

（1）查看网络接口。

```bash
ip netns exec npu-cni ip -br addr
```

如果存在残留的 TAP 接口，回显可能如下（省略 IPv6 地址）：

```text
lo               UNKNOWN    127.0.0.1/8
veth-guest@if9   UP         192.168.123.251/24
tap0_kata        DOWN
```

其中，`tap0_kata` 为 Kata Runtime 创建的 TAP 接口。

如果该接口为本次 Kata 容器关闭后的残留接口，执行：

```bash
ip -n npu-cni link del dev tap0_kata
```

如果 `tap0_kata` 已不存在，则无需删除。

（2）查看 `veth-guest` 的 TC 队列规则。

```bash
ip netns exec npu-cni tc qdisc show dev veth-guest
```

正常情况下，回显如下：

```text
qdisc noqueue 0: root refcnt 2
```

其中，`noqueue 0: root` 为默认队列，无需删除。

如果存在本次 Kata 容器运行后残留的 ingress 队列，回显可能如下：

```text
qdisc noqueue 0: root refcnt 2
qdisc ingress ffff: parent ffff:fff1
```

确认该 ingress 队列为本次 Kata 容器残留后，执行：

```bash
ip netns exec npu-cni tc qdisc del dev veth-guest ingress
```

如果存在由 Kata Runtime 创建的非默认 root 队列，且确认可以删除，执行：

```bash
ip netns exec npu-cni tc qdisc del dev veth-guest root
```

注意：

- 仅在对应残留队列存在时执行删除操作。
- 默认的 `noqueue 0: root` 无需删除。
- 不删除 Kata 软件安装指导中配置的正常基础网络及队列规则。
- 如果不存在 ingress 队列，不需要执行 ingress 删除命令。

（3）重新查看网络接口及 TC 队列。

```bash
ip netns exec npu-cni ip -br addr
```

```bash
ip netns exec npu-cni tc qdisc show dev veth-guest
```

回显示例（省略 IPv6 地址）：

```text
lo               UNKNOWN    127.0.0.1/8
veth-guest@if9   UP         192.168.123.251/24
```

```text
qdisc noqueue 0: root refcnt 2
```

上述回显表示当前环境仅保留基础网络接口，且不存在残留的 TAP 接口及本次 Kata 容器运行后遗留的 TC 队列规则。

其中，`veth-guest` 的 IP 地址以实际网络配置为准，`lo` 接口显示 UNKNOWN 属于正常情况。

### 6.7 检查 Guest 磁盘及宿主机 NPU

（1）检查 Guest RAW 磁盘文件系统。

以下操作在物理宿主机执行。完成前述关机及资源清理后，先确认 Guest 磁盘路径和占用情况，再检查文件系统。

查看 Guest 磁盘路径及文件：

```bash
echo "$RAW"
ls -lh "$RAW"
```

回显示例：

```text
/home/kata-npu/rootfs-ps.raw
-rw-r--r--. 1 root root 40G Dec 1 01:06 /home/kata-npu/rootfs-ps.raw
```

确认路径对应本次关闭的 Kata VM，文件存在；磁盘路径及文件大小以实际环境为准。如果路径不正确或文件不存在，应先核实配置，不要继续检查文件系统。

检查磁盘是否被进程占用：

```bash
fuser -v "$RAW"
```

如果命令无回显，且未提示文件或权限错误，表示未发现进程直接占用该文件。如果显示进程信息，应先确认并释放相关占用。

确认本次 QEMU 已退出，且未重新启动 Kata VM；同时确认该镜像未被挂载或通过 loop 设备使用，如有相关使用，应先解除挂载并释放 loop 设备。

确认 Guest 磁盘已离线、无进程占用，且该 RAW 文件为直接包含 ext4 文件系统的镜像后，执行：

```bash
e2fsck -fn "$RAW"
echo "e2fsck exit code: $?"
```

参数说明：

| 参数 | 含义 |
| --- | --- |
| -f | 强制检查文件系统 |
| -n | 以只读方式检查，不修改文件系统 |

回显示例（省略部分内容）：

```text
Pass 1: Checking inodes, blocks, and sizes
Pass 2: Checking directory structure
Pass 3: Checking directory connectivity
Pass 4: Checking reference counts
Pass 5: Checking group summary information
...
e2fsck exit code: 0
```

退出码为 0，表示本次文件系统检查未发现错误。

如果存在 Journal 未回放、文件系统错误或退出码非 0，应先确认磁盘已离线且存在备份，再进行文件系统问题定位及修复。

注意：如果 RAW 文件包含完整磁盘分区表，而不是直接包含 ext4 文件系统，不应直接对整个 RAW 文件执行上述 `e2fsck` 命令，应按照实际分区结构检查对应文件系统。

（2）查看物理宿主机 NPU 状态。

```bash
npu-smi info
```

确认物理 NPU 正常上线，Health 均为 OK，且后续需要直通的 NPU 未被其他业务占用。

物理 NPU 回显示例可参考第 3.2 节。

### 6.8 创建其他规格的 Kata 容器

完成当前 Kata 容器关闭及资源清理后，如需创建其他 NPU 直通规格的 Kata 容器，从第 3.4 节开始，重新执行环境检查、容器创建及 NPU 设备查询操作。

创建不同规格的容器时，主要调整以下参数：

| 参数 | 说明 |
| --- | --- |
| CARDS | 设置为 1、2、4 或 8 |
| N | 根据 CARDS 自动生成容器名称 |
| VFIO_GROUPS | 根据目标 NPU 选择对应的 VFIO Group 编号 |
| DEVICE_ARGS | 根据 VFIO_GROUPS 重新生成直通设备参数 |

例如，完成单卡 Kata 容器的关闭及资源清理后，如需创建双卡 Kata 容器，在第 3.4 节设置：

```bash
CARDS=2
N="kata-npu${CARDS}-test"
```

在第 4.4 节根据实际查询结果设置双卡对应的 VFIO Group 编号。

以下为参考示例：

```bash
VFIO_GROUPS=(197 206 215 224)
```

重新生成直通设备参数：

```bash
DEVICE_ARGS=()

for group in "${VFIO_GROUPS[@]}"; do
    DEVICE_ARGS+=(--device "/dev/vfio/$group")
done
```

在 Kata VM 内配置容器 NPU 用户态驱动时，将容器名称修改为本次实际创建的容器名称：

```bash
N=kata-npu2-test
R="/run/kata-containers/$N/rootfs"
```

公共变量 CTR、S、CONF、IMG、VM_IP 和 RAW 通过 `/root/kata-env.sh` 统一管理。

如果软件安装路径、镜像地址及网络配置未发生变化，则无需重新修改公共变量。

如果已有 mdev 设备仍然存在且状态正常，无需重新进行 NPU 切分或销毁 mdev 设备。

四卡及八卡直通容器的创建方式与上述操作相同，仅需根据实际直通规格调整容器名称及对应的 VFIO 设备参数。
