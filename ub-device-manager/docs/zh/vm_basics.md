# 使用libvirt创建普通虚拟机参考指导

> [!NOTE] 说明
>
> 该文档旨在帮助对虚拟化零基础的用户快速上手基础的虚拟化软件libvirt，有经验的虚拟化开发者和运维可跳过本文档。

本文以openEuler 24.03 LTS SP4 aarch64为例，介绍如何使用libvirt创建普通虚拟机，以及如何配置大页内存和NUMA。

先完成普通虚拟机创建、登录和网络验证，再参考NPU直通指南添加UB设备。

本文命令默认使用root用户执行。

## 1. 准备环境

### 1.1 检查虚拟化环境

宿主机需要安装QEMU、libvirt、virsh和对应架构的UEFI固件。以下命令以 aarch64 为例。x86_64 宿主机请使用 `qemu-system-x86_64`、OVMF和 x86_64 系统镜像，并按实际安装路径调整命令。

1. 在宿主机执行：

    ```bash
    qemu-system-aarch64 --version
    virsh --version

    systemctl start libvirtd
    virsh -c qemu:///system list --all
    ```

2. 后续 `virsh` 命令统一连接系统级libvirt：

    ```bash
    export LIBVIRT_DEFAULT_URI=qemu:///system
    ```

3. 检查QEMU路径和libvirt支持的固件：

    ```bash
    ls -l /usr/bin/qemu-system-aarch64
    virsh domcapabilities --virttype kvm
    ```

4. 确认输出中 `<os>` 下的 `firmware` 选项包含 `efi`，并按实际路径设置XML中的 `<emulator>`。

### 1.2 准备系统镜像

自行下载openEuler 24.03 LTS SP4 aarch64的qcow2系统镜像，上传到宿主机 `/home/images/`。

以下示例假设镜像文件为：

```text
/home/images/openEuler-24.03-LTS-SP4-aarch64.qcow2
```

1. 如果下载的是 `.xz` 压缩文件，先解压：

    ```bash
    xz -dk /home/images/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz
    ```

2. 为虚拟机复制一份独立磁盘，避免直接修改原始镜像：

    ```bash
    mkdir -p /var/lib/libvirt/images

    cp /home/images/openEuler-24.03-LTS-SP4-aarch64.qcow2 \
      /var/lib/libvirt/images/vm-base.qcow2
    ```

3. 查看磁盘信息：

    ```bash
    qemu-img info /var/lib/libvirt/images/vm-base.qcow2
    ```

4. 如需将虚拟磁盘容量扩大到100 GiB，在虚拟机启动前执行：

    ```bash
    qemu-img resize /var/lib/libvirt/images/vm-base.qcow2 100G
    ```

    > [!NOTE] 说明
    > 可根据实际情况调整磁盘容量，该命令只扩展虚拟磁盘容量，虚拟机内部的分区和文件系统需要另行扩容。

### 1.3 准备虚拟网络

本文使用libvirt的 `default` NAT网络：虚拟机通过虚拟网桥与宿主机通信，并通过宿主机转发访问外部网络。

1. 检查网络：

    ```bash
    virsh net-list --all
    ```

   - 如果存在 `default` 网络但未启动，执行：

     ```bash
     virsh net-start default
     virsh net-autostart default
     ```

   - 如果不存在，可以新建 `/home/default-network.xml`：

     ```xml
     <network>
       <name>default</name>
       <forward mode='nat'/>
       <bridge name='virbr0' stp='on' delay='0'/>
       <ip address='192.168.44.1' netmask='255.255.255.0'>
         <dhcp>
           <range start='192.168.44.100' end='192.168.44.200'/>
         </dhcp>
       </ip>
     </network>
     ```

2. 确认 `192.168.44.0/24` 与现有网络不冲突，且没有其他网络占用 `virbr0`，然后执行：

    ```bash
    virsh net-define /home/default-network.xml
    virsh net-start default
    virsh net-autostart default
    ```

3. 若网络已存在且正常运行，无需重复创建，也不要直接修改正在使用的网桥。

## 2. 准备基础XML

先创建一台16 vCPU、16 GiB普通内存的虚拟机。确认能够启动并登录后，再配置大页和NUMA。

### 2.1 基本概念

| 概念 | 简要说明 |
| --- | --- |
| QEMU/KVM | QEMU提供虚拟硬件，KVM提供内核中的硬件虚拟化能力。 |
| libvirt / virsh | libvirt管理虚拟机，`virsh` 是调用libvirt的命令行工具。 |
| XML | 描述虚拟机CPU、内存、磁盘、网络等配置的文件。 |
| vCPU | 虚拟机可见的逻辑CPU；配置数量不等于自动独占同等数量的宿主机物理核心。 |
| Socket / Core / Thread | 分别表示处理器插槽、核心和硬件线程；虚拟机中显示的拓扑可以与宿主机不同。 |
| NUMA | 将CPU和内存划分为多个节点；CPU访问本节点内存通常更有利于性能。 |

### 2.2 XML示例

> **普通虚拟机必配**：请在基础XML的 `<domain>` 下直接添加 `<seclabel type="none"></seclabel>`。缺少该配置时，QEMU可能因权限不足而无法访问 `ubmempfd` 驱动的设备节点 `/dev/ubmempfd`，导致虚拟机启动失败。

以下普通虚拟机XML以 aarch64（ARM64）为例。运行 `uname -m` 查看宿主机架构。若输出为 `x86_64`，请按右列调整示例。

| 配置项 | aarch64（ARM64） | x86_64（64位 x86） |
| --- | --- | --- |
| `<os>` 下的 `<type>` | `<type arch='aarch64' machine='virt'>hvm</type>` | `<type arch='x86_64' machine='q35'>hvm</type>` |
| `<features>` | 保留 `<acpi/>` 和 `<gic version='3'/>` | 保留 `<acpi/>`，删除 `<gic>` |
| `<serial>` 下的 `<target>` | `<target type='system-serial' port='0'/>` | `<target type='isa-serial' port='0'/>` |
| `<emulator>` 路径示例 | `/usr/bin/qemu-system-aarch64` | `/usr/bin/qemu-system-x86_64` |
| UEFI固件 | ARM64 UEFI | OVMF |

两种配置均保留 `<os firmware='efi'>` 和 `<console>`。请安装对应架构的UEFI固件，使用同架构且支持UEFI启动的磁盘镜像，并将 `<emulator>` 和 `<disk>` 下的 `<source file='…'/>` 设为宿主机上的实际路径。x86_64 配置仅用于普通虚拟机，本文的NPU直通示例基于 aarch64。

在宿主机创建 `/home/vm-base.xml`：

```xml
<domain type='kvm'>
  <name>vm-base</name>
  <seclabel type="none"></seclabel>

  <!-- 16 GiB 内存 -->
  <memory unit='GiB'>16</memory>
  <currentMemory unit='GiB'>16</currentMemory>

  <!-- 16 个 vCPU -->
  <vcpu placement='static'>16</vcpu>

  <os firmware='efi'>
    <type arch='aarch64' machine='virt'>hvm</type>
    <boot dev='hd'/>
  </os>

  <features>
    <acpi/>
    <gic version='3'/>
  </features>

  <cpu mode='host-passthrough' check='none'/>

  <clock offset='utc'/>

  <on_poweroff>destroy</on_poweroff>
  <on_reboot>restart</on_reboot>
  <on_crash>destroy</on_crash>

  <devices>
    <emulator>/usr/bin/qemu-system-aarch64</emulator>

    <disk type='file' device='disk'>
      <driver name='qemu' type='qcow2'/>
      <source file='/var/lib/libvirt/images/vm-base.qcow2'/>
      <target dev='vda' bus='virtio'/>
    </disk>

    <interface type='network'>
      <source network='default'/>
      <model type='virtio'/>
    </interface>

    <serial type='pty'>
      <target type='system-serial' port='0'/>
    </serial>

    <console type='pty'>
      <target type='serial' port='0'/>
    </console>
  </devices>
</domain>
```

主要配置说明：

| 配置 | 说明 |
| --- | --- |
| `<name>` | 虚拟机名称，同一宿主机上不能重复。 |
| `<memory>`、`<currentMemory>` | 本例均设置为16 GiB。 |
| `<vcpu>` | 虚拟机的vCPU数量。 |
| `host-passthrough` | 向虚拟机暴露宿主机CPU特性。 |
| `<os firmware='efi'>` | 由libvirt自动选择与架构和机型匹配的UEFI固件。 |
| `<disk>` | 虚拟机磁盘，本例使用独立的qcow2文件。 |
| `<interface>` | 普通virtio虚拟网卡，接入 `default` 网络，不涉及智能网卡直通。 |
| `<console>` | 用于通过 `virsh console` 连接串口控制台。 |

> [!NOTE] 说明
> 创建多台虚拟机时，需要使用不同的名称和独立磁盘文件。

## 3. 创建、登录和验证

### 3.1 定义并启动虚拟机

在宿主机执行：

```bash
virsh define /home/vm-base.xml
virsh start vm-base
virsh list --all
```

`define` 保存虚拟机配置，`start` 启动虚拟机。

### 3.2 使用控制台登录

请执行以下命令：

```bash
virsh console vm-base
```

连接成功后，按回车键，使用镜像已配置的账户登录。

如需退出控制台使用 `Ctrl+]`，该操作不会关闭虚拟机。

控制台显示依赖虚拟机系统已启用相应串口输出和登录服务；仅添加XML控制台节点并不能保证出现登录提示。

### 3.3 查看IP并使用SSH

镜像内启用了DHCP客户端后，通常可以从 `default` 网络获取地址。

在宿主机查看DHCP租约：

```bash
virsh net-dhcp-leases default
```

也可以在虚拟机内查看：

```bash
ip -br addr
ip route
```

假设虚拟机获得 `192.168.44.100`，在宿主机连接：

```bash
ssh root@192.168.44.100
```

实际用户名以镜像配置为准。使用SSH还需要虚拟机内的SSH服务已启动、认证方式有效，并允许相应网络流量。

此类NAT网络地址通常用于宿主机连接虚拟机。PC直接连接该地址需要额外的路由、跳板或端口转发配置。

### 3.4 验证网络

在虚拟机内执行：

```bash
ip route
getent hosts repo.openeuler.org
curl -I https://repo.openeuler.org
```

如果宿主机访问外网需要代理，虚拟机也需要配置可访问的代理地址，例如：

```bash
export http_proxy=http://代理地址:端口
export https_proxy=http://代理地址:端口
```

代理地址必须能够从虚拟机访问，不能直接照搬宿主机上的 `127.0.0.1`。宿主机设置的代理环境变量不会自动传入虚拟机。

## 4. 配置大页内存和NUMA

以下操作在普通虚拟机验证成功后进行。

1. 先正常关闭虚拟机，并确认状态为 `shut off`：

    ```bash
    virsh shutdown vm-base
    virsh domstate vm-base
    ```

2. 修改 `/home/vm-base.xml` 后，需要重新执行 `virsh define`，再启动虚拟机。

### 4.1 配置大页内存

大页需要在宿主机提前预留。建议优先使用1 GiB大页，环境不支持或无法满足分配要求时使用2 MiB大页。

下面两种规格二选一，以16 GiB内存为例：

| 大页规格 | 所需页数 |
| --- | --- |
| 1 GiB | 16 |
| 2 MiB | 8192 |

以下设置为指定页池的目标总页数，不是追加数量。宿主机已有其他大页虚拟机时，需要合并计算资源需求。

#### 方案一：1 GiB大页

在宿主机执行：

```bash
echo 16 > /sys/kernel/mm/hugepages/hugepages-1048576kB/nr_hugepages

cat /sys/kernel/mm/hugepages/hugepages-1048576kB/nr_hugepages
cat /sys/kernel/mm/hugepages/hugepages-1048576kB/free_hugepages
```

在XML中，与 `<memory>` 同级添加：

```xml
<memoryBacking>
  <hugepages>
    <page size='1048576' unit='KiB'/>
  </hugepages>
</memoryBacking>
```

#### 方案二：2 MiB大页

在宿主机执行：

```bash
echo 8192 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages

cat /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages
cat /sys/kernel/mm/hugepages/hugepages-2048kB/free_hugepages
```

在XML中添加：

```xml
<memoryBacking>
  <hugepages>
    <page size='2048' unit='KiB'/>
  </hugepages>
</memoryBacking>
```

如果实际预留数量不足，不能直接启动。尤其是1 GiB大页，运行时可能因连续内存不足而分配失败，需要调整资源或在开机阶段预留。

上述命令为运行时配置，重启宿主机后需要重新配置或设置持久化预留。

#### 检查大页挂载

1. 宿主机需要提供对应规格的hugetlbfs挂载：

    ```bash
    findmnt -t hugetlbfs
    ```

2. 如果尚未挂载所选规格，可按需执行其中一组：

   - 1 GiB大页

      ```bash
      mkdir -p /dev/hugepages-1G
      mount -t hugetlbfs -o pagesize=1G none /dev/hugepages-1G
      ```

   - 2 MiB大页

      ```bash
      mkdir -p /dev/hugepages-2M
      mount -t hugetlbfs -o pagesize=2M none /dev/hugepages-2M
      ```

3. 完成1 GiB大页分配和挂载后，在宿主机上重启`libvirtd`服务，使其识别新增的挂载点。

    ```bash
    systemctl restart libvirtd
    systemctl is-active libvirtd
    ```

    确认服务状态为`active`后，再创建使用1 GiB大页的虚拟机。

4. 如果创建虚拟机时仍提示找不到大页挂载点，请检查libvirt的大页目录配置，并确保libvirt和QEMU均可访问对应挂载点。

### 4.2 配置双NUMA

NUMA配置需要结合宿主机实际拓扑，不能直接照搬CPU编号。

在宿主机查看拓扑：

```bash
lscpu
lscpu -e=CPU,NODE,SOCKET,CORE
numactl --hardware
```

下面仅演示配置方法，假设：

- 宿主机NUMA 0包含CPU 0～7。
- 宿主机NUMA 1包含CPU 8～15。
- 两个节点均有足够的可用内存。
- 虚拟机使用16 vCPU、16 GiB内存，每个虚拟机NUMA分配8 vCPU和8 GiB内存。

**修改CPU配置**

将原XML中的 `<cpu .../>` 替换为以下内容，这里的 `cpus` 是虚拟机vCPU编号。

```xml
<cpu mode='host-passthrough' check='none'>
  <numa>
    <cell id='0' cpus='0-7' memory='8' unit='GiB'/>
    <cell id='1' cpus='8-15' memory='8' unit='GiB'/>
  </numa>
</cpu>
```

**添加内存绑定**

在与 `<cpu>` 同级添加宿主机内存绑定。其中，`cellid` 是虚拟机NUMA编号，`nodeset` 是宿主机NUMA编号。

```xml
<numatune>
  <memory mode='strict' nodeset='0-1'/>
  <memnode cellid='0' mode='strict' nodeset='0'/>
  <memnode cellid='1' mode='strict' nodeset='1'/>
</numatune>
```

**添加CPU绑定**

再添加CPU绑定：

```xml
<cputune>
  <vcpupin vcpu='0' cpuset='0'/>
  <vcpupin vcpu='1' cpuset='1'/>
  <vcpupin vcpu='2' cpuset='2'/>
  <vcpupin vcpu='3' cpuset='3'/>
  <vcpupin vcpu='4' cpuset='4'/>
  <vcpupin vcpu='5' cpuset='5'/>
  <vcpupin vcpu='6' cpuset='6'/>
  <vcpupin vcpu='7' cpuset='7'/>
  <vcpupin vcpu='8' cpuset='8'/>
  <vcpupin vcpu='9' cpuset='9'/>
  <vcpupin vcpu='10' cpuset='10'/>
  <vcpupin vcpu='11' cpuset='11'/>
  <vcpupin vcpu='12' cpuset='12'/>
  <vcpupin vcpu='13' cpuset='13'/>
  <vcpupin vcpu='14' cpuset='14'/>
  <vcpupin vcpu='15' cpuset='15'/>
</cputune>
```

> [!NOTE] 说明
> `vcpu` 为虚拟机CPU编号，`cpuset` 为宿主机逻辑CPU编号。绑核本身不会阻止其他宿主机进程使用这些CPU。

**大页内存配置**

双NUMA同时使用大页时，需要在对应宿主机节点分别预留足够的大页。例如，每个节点提供8 GiB：

- 使用1 GiB大页：每个节点8页

    ```bash
    echo 8 > /sys/devices/system/node/node0/hugepages/hugepages-1048576kB/nr_hugepages
    echo 8 > /sys/devices/system/node/node1/hugepages/hugepages-1048576kB/nr_hugepages
    ```

- 使用2 MiB大页：每个节点4096页

    ```bash 
    echo 4096 > /sys/devices/system/node/node0/hugepages/hugepages-2048kB/nr_hugepages
    echo 4096 > /sys/devices/system/node/node1/hugepages/hugepages-2048kB/nr_hugepages
    ```

请根据需求两种规格二选一，并检查相应节点的 `free_hugepages`。严格绑定内存时，宿主机其他节点有空闲大页，也不能替代目标节点的大页。

### 4.3 应用并检查配置

在宿主机执行：

```bash
virsh define /home/vm-base.xml
virsh start vm-base

virsh vcpupin vm-base
virsh numatune vm-base
```

在虚拟机内检查：

```bash
lscpu
free -h
```

宿主机为虚拟机内存使用大页，并不意味着虚拟机内部也自动配置了大页。

## 5. 常用操作与问题排查

### 5.1 常用命令

| 操作 | 命令 |
| --- | --- |
| 查看全部虚拟机 | `virsh list --all` |
| 查看状态 | `virsh domstate vm-base` |
| 查看当前XML | `virsh dumpxml vm-base` |
| 启动 | `virsh start vm-base` |
| 正常关机 | `virsh shutdown vm-base` |
| 强制停止 | `virsh destroy vm-base` |
| 取消定义 | `virsh undefine vm-base` |

**注意事项**

1. `shutdown` 需要等待虚拟机完成关机。`destroy` 相当于强制断电，可能造成未保存数据丢失。

2. 取消定义前应先关闭虚拟机。对于带有独立NVRAM的虚拟机，删除时可能还需要按提示处理NVRAM。

3. 上述取消定义命令不会删除qcow2磁盘文件。

4. 普通虚拟机能够正常启动、登录和联网后，即可将相应XML作为NPU直通的基础配置。

5. NPU直通由ub-device-manager补充bus instance和相关UB VFE（Virtual Function Entity，虚拟功能实体）的直通配置，具体操作见NPU直通指南。删除由ub-device-manager创建的NPU直通虚拟机时，应使用其删除命令，完成虚拟机和UB设备绑定资源的清理。
