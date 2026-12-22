# ub-device-manager快速开始

本文介绍从源码构建到创建第一台NPU直通虚拟机的基本流程。

示例虚拟机规格如下：

| 项目 | 配置 |
| --- | --- |
| 操作系统 | openEuler 24.03 LTS SP4 aarch64 |
| CPU | 16 vCPU |
| 内存 | 16GiB，使用2MiB大页 |
| 磁盘 | qcow2系统盘 |
| 网络 | libvirt `default` 网络 |
| NPU | 1张 |

除特别说明外，本文命令均在宿主机上使用root用户执行。

## 1. 前置条件

宿主机应满足以下条件：

- 使用openEuler 24.03 LTS SP3或以上版本，架构为aarch64。
- 已安装Python 3.11。
- 已安装Git和xz等基础工具。
- 已安装产品配套的NPU驱动。
- 如需同时直通Hi1825网卡，已安装产品配套的网卡驱动。
- 已获取UBS Engine（UB Service Core Engine）及其配套软件。
- 已获取与操作系统配套、支持UB直通的QEMU、libvirt及aarch64 UEFI固件。
- 已配置与操作系统版本对应的软件源。

## 2. 构建并安装

### 2.1 获取源码

获取ubs-virt仓库的 `master` 分支，并进入ub-device-manager目录：

```bash
git clone -b master https://atomgit.com/openeuler/ubs-virt.git
cd ubs-virt/ub-device-manager
```

### 2.2 安装依赖

1. 安装构建及基础工具：

    ```bash
    dnf install -y rpm-build tar gzip sudo dmidecode
    ```

2. Python运行时依赖无需手动执行pip安装：RPM已通过`Requires`声明依赖。使用`dnf install`/`yum install`安装RPM时会自动安装依赖；若使用`rpm -ivh`安装，需先按[安装部署指导](./install.md)的2.2.5节确保前置依赖已安装。

### 2.3 构建RPM

1. 执行构建：

    ```bash
    bash build_rpm.sh
    ```

2. 构建完成后，查看生成的软件包：

    ```bash
    ls -lh output/ub-device-manager-*.aarch64.rpm
    ```

### 2.4 安装RPM

1. 确认匹配到的软件包为目标版本，然后使用dnf或yum安装（推荐，会自动安装依赖）：

    ```bash
    dnf install -y ./output/ub-device-manager-*.aarch64.rpm
    ```

    如果已确保所有前置依赖均已安装，也可以使用：

    ```bash
    rpm -ivh output/ub-device-manager-*.aarch64.rpm
    ```

2. 检查安装结果：

    ```bash
    rpm -q ub-device-manager
    ```

3. 安装过程会创建 `ub-device-manager` 服务账户，并安装程序、配置文件和systemd服务文件。

4. 详细说明参见[构建指导](./build.md)和[安装部署指导](./install.md)。

## 3. 准备驱动和依赖服务

### 3.1 检查宿主机内核驱动

1. 检查NPU驱动：

    ```bash
    npu-smi info
    ```

    确认能够正常显示宿主机NPU信息。

2. 加载UB直通相关内核模块：

    ```bash
    modprobe ubmempfd
    modprobe vfio-ub
    ```

3. 检查模块是否已加载：

    ```bash
    lsmod | grep -E 'ubmempfd|vfio_ub'
    ```

### 3.2 安装并配置libvirt和QEMU

1. 安装虚拟化组件及UEFI固件：

    ```bash
    dnf install -y 'libvirt*' 'qemu*' edk2-aarch64 python3-libvirt
    ```

2. 编辑libvirt配置文件：

    ```bash
    vi /etc/libvirt/libvirtd.conf
    ```

3. 设置以下配置项。已有同名配置时，修改原配置，避免重复添加：

    ```ini
    auth_unix_rw = "none"
    log_level = 2
    log_outputs = "2:file:/var/log/libvirt/libvirtd.log"
    ```

4. 编辑QEMU配置文件：

    ```bash
    vi /etc/libvirt/qemu.conf
    ```

5. 设置以下配置项，保留本例所需的设备访问配置：

    ```ini
    user = "root"
    group = "root"
    seccomp_sandbox = 0
    namespaces = []

    cgroup_device_acl = [
        "/dev/null", "/dev/full", "/dev/zero",
        "/dev/random", "/dev/urandom",
        "/dev/ptmx", "/dev/kvm",
        "/dev/vfio/vfio", "/dev/ubmempfd",
        "/dev/rtc"
    ]
    ```

6. 配置完成后，启动libvirtd服务；如果服务已经运行，应在允许重启的维护时段重启以加载配置：

    ```bash
    systemctl restart libvirtd
    ```

7. 检查服务状态：

    ```bash
    systemctl status libvirtd --no-pager
    ```

8. 确认状态为 `active (running)`。执行以下命令检查基本管理功能：

    ```bash
    virsh list --all
    ```

    命令能够正常返回虚拟机列表（允许为空），说明libvirt基本管理功能可用。

### 3.3 安装UBS Engine及其依赖

1. 安装昇腾场景所需的UBS Engine软件包：

    ```bash
    export ENABLE_AI=true
    dnf install -y ubs-engine
    ```

2. 安装客户端运行时库、UBS Engine Python API及依赖工具：

    ```bash
    dnf install -y ubs-engine-client-libs python3-ubs-engine ipmitool
    ```

### 3.4 配置访问权限并启动ub-device-manager

1. ub-device-manager默认配置文件为：

    ```output
    /etc/ub_device_manager/ub_device_manager.toml
    ```

2. 配置项说明见[配置文件说明](./configuration.md)。libvirt的 `auth_unix_rw = "none"` 应已按[安装并配置libvirt和QEMU](#32-安装并配置libvirt和QEMU)配置并重启生效；已有环境也需要检查，配置说明见[安装部署指导](./install.md#222-安装虚拟化组件)。

3. 将 `ub-device-manager` 服务账户加入 `ubse` 组：

    ```bash
    usermod -aG ubse ub-device-manager
    ```

4. 编辑UBS Engine权限配置文件：

    ```bash
    vi /etc/ubse/ubse_auth_default.conf
    ```

5. 在已有的 `[auth.user.default]` 配置段中添加以下内容；如果已存在该用户，检查并修改原配置，避免重复添加：

    ```ini
    ub-device-manager = default_op
    ```

6. 配置完成后，重启UBS Engine服务，使授权配置生效：

    ```bash
    systemctl restart ubse
    systemctl status ubse --no-pager
    ```

7. 启动ub-device-manager，并设置开机自启动：

    ```bash
    systemctl daemon-reload
    systemctl enable --now ub-device-manager
    systemctl status ub-device-manager --no-pager
    ```

    > [!NOTE] 说明
    > 如果ub-device-manager已经运行，修改配置或用户组后需执行 `systemctl restart ub-device-manager`。

8. 查询NPU设备：

    ```bash
    ubdmctl npu list
    ```

    确认命令执行成功，并能够查看设备ID、GUID和绑定状态。`bus_guid` 为空表示设备当前未绑定。

### 3.5 检查SMBIOS表的type 131信息

> [!NOTE] 说明
> NPU直通虚拟机前，需要确保宿主机的SMBIOS表的type 131信息符合要求。
执行以下dmidecode命令，读取SMBIOS表中类型编号为131的记录。

```bash
dmidecode -t 131
```

确保命令有回显，且回显字段的Header and Data内容中，第5个字节为00，而非FF。

回显示例：

```text
# sudo dmidecode -t 131
# dmidecode 3.5
Getting SMBIOS data from sysfs.
SMBIOS 3.6.0 present.
# SMBIOS implementations newer than version 3.5.0 are not
# fully supported by this version of dmidecode.

Handle 0x0032, DMI type 131, 77 bytes
OEM-specific Type
  Header and Data:
    83 4D 32 00 00 FF FF FF 08 02 00 00 00 FF FF 01
    00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
    00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
    00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
    00 00 00 00 00 00 00 00 00 00 00 00 00
  Strings:
    UB INFO
```

> [!NOTE] 说明
> 
> 回显示例中，Header and Data内容中，第5个字节为00。
> SMBIOS中的Header and Data，第5个字节为Flag字段，表示BMC获取情况，00表示获取成功，FF表示获取失败，需保证BMC获取成功，否则会影响后续NPU直通虚拟机流程。

## 4. 准备镜像、网络和基础XML

### 4.1 准备系统镜像

根据虚拟机操作系统要求，从openEuler官网获取对应版本的qcow2镜像压缩包。本例使用[openEuler 24.03 LTS SP4 aarch64镜像](https://repo.openeuler.org/openEuler-24.03-LTS-SP4/virtual_machine_img/aarch64/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz)。

1. 创建镜像存放目录：

    ```bash
    mkdir -p /home/image
    ```

2. 将下载的镜像压缩包上传至该目录，确认文件存在后解压：

    ```bash
    ls -lh /home/image/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz
    xz -d /home/image/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz
    ```

3. 将解压后的镜像复制为虚拟机独立磁盘：

    ```bash
    mkdir -p /var/lib/libvirt/images
    cp /home/image/openEuler-24.03-LTS-SP4-aarch64.qcow2 \
      /var/lib/libvirt/images/vm-npu.qcow2
    ```

镜像的初始登录账户、密码或SSH密钥配置方式，以openEuler官方镜像说明为准。

### 4.2 准备虚拟网络

1. 查看虚拟网络：

    ```bash
    virsh net-list --all
    ```

2. 本例使用 `default` 网络。回显示例如下，表示该网络已启动并设置为自动启动：

    ```output
    Name      State    Autostart   Persistent
    --------------------------------------------
    default   active   yes         yes
    ```

3. 如果网络不存在或尚未启动，按照[普通虚拟机创建指导](./vm_basics.md)完成网络准备。

### 4.3 准备基础XML

> **普通虚拟机必配**：请在基础XML的 `<domain>` 下直接添加 `<seclabel type="none"></seclabel>`。缺少该配置时，QEMU可能因权限不足而无法访问 `ubmempfd` 驱动的设备节点 `/dev/ubmempfd`，导致虚拟机启动失败。

本例的基础XML配置如下：

| 配置项 | 值 |
| --- | --- |
| 虚拟机名称 | `vm-npu` |
| vCPU数量 | `16` |
| 内存 | `16GiB` |
| 大页规格 | `2MiB` |
| 磁盘路径 | `/var/lib/libvirt/images/vm-npu.qcow2` |
| 网络 | `default` |

创建并编辑虚拟机XML文件：

```bash
vi /home/vm-npu.xml
```

以下普通虚拟机XML以 aarch64（ARM64）为例。运行 `uname -m` 查看宿主机架构。若输出为 `x86_64`，请按右列调整示例。

| 配置项 | aarch64（ARM64） | x86_64（64位 x86） |
| --- | --- | --- |
| `<os>` 下的 `<type>` | `<type arch='aarch64' machine='virt'>hvm</type>` | `<type arch='x86_64' machine='q35'>hvm</type>` |
| `<features>` | 保留 `<acpi/>` 和 `<gic version='3'/>` | 保留 `<acpi/>`，删除 `<gic>` |
| `<serial>` 下的 `<target>` | `<target type='system-serial' port='0'/>` | `<target type='isa-serial' port='0'/>` |
| `<emulator>` 路径示例 | `/usr/bin/qemu-system-aarch64` | `/usr/bin/qemu-system-x86_64` |
| UEFI固件 | ARM64 UEFI | OVMF |

两种配置均保留 `<os firmware='efi'>` 和 `<console>`。请安装对应架构的UEFI固件，使用同架构且支持UEFI启动的磁盘镜像，并将 `<emulator>` 和 `<disk>` 下的 `<source file='…'/>` 设为宿主机上的实际路径。x86_64 配置仅用于普通虚拟机，本文的NPU直通示例基于 aarch64。

按宿主机架构调整以下内容并保存：

```xml
<domain type='kvm'>
  <name>vm-npu</name>
  <seclabel type="none"></seclabel>
  <memory unit='GiB'>16</memory>
  <currentMemory unit='GiB'>16</currentMemory>
  <memoryBacking>
    <hugepages>
      <page size='2' unit='MiB'/>
    </hugepages>
  </memoryBacking>

  <vcpu placement='static'>16</vcpu>

  <os firmware='efi'>
    <type arch='aarch64' machine='virt'>hvm</type>
    <boot dev='hd'/>
  </os>

  <features>
    <acpi/>
    <gic version='3'/>
  </features>

  <cpu mode='host-passthrough'/>

  <clock offset='utc'/>

  <devices>
    <emulator>/usr/libexec/qemu-kvm</emulator>

    <disk type='file' device='disk'>
      <driver name='qemu' type='qcow2'/>
      <source file='/var/lib/libvirt/images/vm-npu.qcow2'/>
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

## 5. 分配2MiB大页

16GiB内存需要8192个2MiB大页。在没有其他大页业务的示例环境中，执行：

```bash
echo 8192 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages
cat /sys/kernel/mm/hugepages/hugepages-2048kB/free_hugepages
```

确认空闲大页数量不少于8192。`nr_hugepages` 设置的是目标总页数；如果宿主机已有其他大页业务，应合并计算需求。

## 6. 创建NPU直通虚拟机

### 6.1 查询可用设备

```bash
ubdmctl npu list
```

从返回结果中选择未绑定的设备，例如 `1-1`。

### 6.2 创建虚拟机

以下两种方式二选一。

- 方式一：指定一张NPU。

    ```bash
    ubdmctl vm create \
      --xml_path /home/vm-npu.xml \
      --upi 0x000f \
      --npu_ids 1-1
    ```

    将 `1-1` 替换为实际设备ID。

- 方式二：不指定设备ID，由系统自动选择一张空闲NPU。

    ```bash
    ubdmctl vm create \
      --xml_path /home/vm-npu.xml \
      --upi 0x000f \
      --npu_count 1
    ```

> [!NOTE] 说明
> `--upi` 为用户隔离标识，应按实际业务分配，取值范围为 `0x0001` ～ `0x0fff`。

如需同时申请NPU配套的Hi1825智能网卡VFE（Virtual Function Entity，虚拟功能实体），在创建命令中增加以下参数：

```text
--need_nic true
```

省略 `--mac_list` 时，服务端会为每张配套 VFE 随机生成 MAC 地址（显式传空数组会被拒绝，返回 422）；`--svlan` 省略时默认 1，也可显式指定 MAC 与 S-VLAN ID：

```text
--need_nic true --mac_list 02:00:00:00:00:01,02:00:00:00:00:02 --svlan 1
```

## 7. 验证创建结果

请按以下步骤执行：

1. 查看虚拟机状态：

    ```bash
    virsh list --all
    ```

2. 查看设备绑定状态，确认已直通设备的 `bus_guid` 字段非空。

    ```bash
    ubdmctl npu list
    ```

3. 连接虚拟机控制台：

    ```bash
    virsh console vm-npu
    ```

    以下操作在虚拟机内完成：等待操作系统启动完成，按回车查看登录提示，再使用镜像配置的账户登录。初始账户和认证方式以openEuler官方镜像说明为准。使用 `Ctrl+]` 退出控制台。

4. 如需使用SSH登录，应按实际环境配置虚拟机网络、SSH服务和认证方式。

5. 虚拟机创建成功并不代表虚拟机内的NPU驱动已就绪。登录虚拟机后，还需要安装与服务器产品配套的HDK（Hardware Developer Kit，硬件开发工具包）驱动，并按配套说明验证NPU功能。

## 8. 删除示例虚拟机

不再使用时，请在宿主机执行以下命令：

```bash
ubdmctl vm delete vm-npu
```

> [!NOTE] 说明
> 应通过ub-device-manager完成虚拟机删除和相关设备解绑。
> 仅执行 `virsh undefine` 不会调用UBS Engine释放设备绑定。
