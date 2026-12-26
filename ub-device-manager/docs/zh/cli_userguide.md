# ubdmctl CLI使用指南

## 1. 概述

`ubdmctl` 是ub-device-manager提供的命令行工具，通过本机服务完成虚拟机和NPU设备管理。

本文将介绍以下命令：

| 命令 | 作用 |
| --- | --- |
| `ubdmctl npu list` | 查询本机NPU设备信息及绑定状态。 |
| `ubdmctl npu bind` | 申请NPU对应的UB VFE（Virt Function Entity，虚拟功能实体），并绑定到bus instance。 |
| `ubdmctl npu unbind` | 解绑指定bus instance下的相关UB设备。 |
| `ubdmctl vm create` | 根据基础XML和NPU设备需求，定义并启动虚拟机。 |
| `ubdmctl vm delete` | 删除虚拟机，并解绑其关联的UB设备。 |

以下命令默认使用root用户执行。请确保已完成软件安装和服务授权，并启动ub-device-manager服务。

### 内核模块检查

- 确认输出中同时包含 `vfio_ub` 和 `ubmempfd`：

  ```bash
  lsmod | grep -E '^(vfio_ub|ubmempfd)[[:space:]]'
  ```

- 若未加载，请依次执行：

  ```bash
  modprobe vfio-ub
  modprobe ubmempfd
  ```

### 自动管理或手动配置XML

通常使用 `ubdmctl vm create` 创建虚拟机、`ubdmctl vm delete` 删除虚拟机，组件将自动处理设备绑定和解绑。仅在需要自定义虚拟机XML配置时，才需执行 `ubdmctl npu bind` 和 `ubdmctl npu unbind`命令。

## 2. 查看帮助

可逐级查看命令分组和具体参数：

```bash
ubdmctl --help
ubdmctl npu --help
ubdmctl vm --help
ubdmctl npu bind --help
ubdmctl vm create --help
```

> [!NOTE] 说明
> 命令参数名称中的单词使用下划线连接，例如 `--npu_ids`、`--xml_path`、`--need_nic`。

## 3. NPU管理命令

### 3.1 查询NPU

#### 功能

查询本机NPU对应的设备ID、GUID和bus instance绑定信息。

#### 命令格式

```bash
ubdmctl npu list
```

#### 返回字段

| 字段 | 说明 |
| --- | --- |
| `id` | NPU设备ID。 |
| `guid` | 该设备对应的UB设备GUID。 |
| `bus_guid` | 已绑定的bus instance GUID；为空表示当前未绑定。 |

创建虚拟机或绑定设备时，应使用本命令返回的设备ID，切勿直接使用npu-smi中的设备编号。

### 3.2 绑定NPU

#### 功能

按指定ID或数量申请NPU对应的UB设备，通过UBSE创建相应的VFE和bus instance，并将VFE绑定到bus instance。

> [!NOTE] 说明
> 该命令只完成设备分配和绑定，不创建虚拟机。

#### 命令格式

- 按ID申请：

  ```bash
  ubdmctl npu bind [--upi UPI] --ids IDS
  ```

- 按数量申请：

  ```bash
  ubdmctl npu bind [--upi UPI] --count COUNT
  ```

#### 参数说明

| 参数 | 是否必填 | 说明 |
| --- | --- | --- |
| `--upi` | 否 | 十六进制用户隔离标识，取值范围为 `0x0001` ～ `0x0fff`，默认为 `0x0001`。 |
| `--ids` | 与 `--count` 二选一 | 指定设备ID，多个ID使用逗号分隔，不允许重复。 |
| `--count` | 与 `--ids` 二选一 | 自动选择的空闲NPU数量，支持 `1`、`2`、`4`、`8`、`16`。 |
| `--need_nic` | 否 | 是否同时申请NPU配套的Hi1825智能网卡VFE，默认 `false`。当为 `true` 时才允许传入 `--mac_list`、`--svlan`。 |
| `--mac_list` | 否 | 为每张 NPU 的配套网卡 VFE 指定 MAC 地址，按 NPU 顺序对应。多个地址使用逗号分隔（`--mac_list 02:00:00:00:00:01,02:00:00:00:00:02`），也可以用方括号形式（`--mac_list [02:00:00:00:00:01,02:00:00:00:00:02]`）。开启 `--need_nic` 时可选：省略则服务端为每张 VFE 随机生成一个本地管理 MAC；提供时不能为空数组，数量必须等于 NPU 数量，地址不能重复。 |
| `--svlan` | 否 | 写入每张配套网卡 VFE 的 S-VLAN ID，范围 `1`～`4094`，默认 `1`。 |

> [!NOTE] 说明
>
> - 指定ID时，设备数量也只能为 `1`、`2`、`4`、`8` 或 `16` 个。
> - NPU与配套的Hi1825智能网卡一一对应。
> - `--need_nic` 需要显式传入布尔值，例如 `--need_nic true`。
> - `--need_nic` 为 `false` 时不能传入 `--mac_list` 和 `--svlan`。
> - `--svlan` 超出 `1`～`4094` 时服务端接口校验直接拒绝（422）。
> - `--mac_list` 省略时服务端随机生成；显式传空数组（如 `--mac_list []`）会被服务端接口校验拒绝（422），不会触发随机生成。
> - `--mac_list` 也接受 JSON 数组写法 `'["02:00:00:00:00:01","02:00:00:00:00:02"]'`；直接写 `[02:00:00:00:00:01,02:00:00:00:00:02]`（shell 会去掉内层引号）同样可以识别。方括号内的元素统一按字符串处理，`[1,2,3]` 等价于 `["1","2","3"]`。

#### 使用示例

- 绑定一张NPU：

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --ids 1-1
  ```

- 绑定两张指定NPU：

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --ids 1-1,1-2
  ```

- 自动选择8张空闲NPU：

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --count 8
  ```

- 同时申请配套智能网卡VFE：

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --ids 1-1 \
    --need_nic true \
    --mac_list 02:00:00:00:00:01
  ```

#### 返回信息

| 字段 | 说明 |
| --- | --- |
| `tid` | ubmempfd驱动内存映射配置参数之一，用于补充虚拟机XML。 |
| `uba` | ubmempfd驱动内存映射配置参数之一，用于补充虚拟机XML。 |
| `size` | ubmempfd驱动内存映射配置参数之一，用于补充虚拟机XML。 |
| `bus_guid` | 本次分配的bus instance GUID，用于XML配置和后续解绑。 |
| `devices` | 已绑定的设备列表，每项包含设备ID、GUID和类型。 |

设备绑定成功后，请保存本次返回结果，并据此补充虚拟机XML，以完成UB直通虚拟机的创建。

申请配套智能网卡后，`devices` 中还会包含相应的 `NIC_VFE`。

### 3.3 解绑NPU

#### 功能

根据bus instance GUID查询其下绑定的相关UB设备，并调用UBSE（UB Service Core Engine）释放绑定。

解绑范围按bus instance确定，不是按单个NPU ID确定。

#### 命令格式

```bash
ubdmctl npu unbind --bus_guid BUS_GUID
```

#### 参数说明

| 参数 | 是否必填 | 说明 |
| --- | --- | --- |
| `--bus_guid` | 是 | 绑定时返回的bus instance GUID。 |

将 `BUS_GUID` 替换为绑定时返回的实际值。解绑后检查：

```bash
ubdmctl npu list
```

#### 注意事项

- 该命令不会自动停止虚拟机，也不会取消虚拟机定义。
- 解绑前，应确认相关设备不再被运行中的虚拟机使用。虚拟机运行期间，对其正在使用的NPU VFE执行解绑会失败。
- 通过 `ubdmctl vm create` 创建的虚拟机，通常使用 `ubdmctl vm delete` 完成删除和解绑，无需再单独执行本命令。

## 4. 虚拟机管理命令

### 4.1 创建虚拟机

#### 功能

根据用户提供的基础XML和设备需求创建虚拟机。

- 请求NPU时，组件完成设备分配和绑定，补充UB直通与宿主SMBIOS Type 131配置，再调用libvirt定义并启动虚拟机。

- 不请求NPU时，使用基础XML定义并启动普通虚拟机。

#### 命令格式

> [!NOTE] 说明
>
> 建议优先使用 `--xml_path` 指定宿主机上XML文件的绝对路径，例如 `/home/vm-base.xml`。相对路径以服务进程的工作目录为准。
>
> XML文件可存放在任意目录，但 `ub-device-manager` 服务账户需对各级目录有执行权限，对文件有读取权限。**请勿指定 `/root` 下的文件，服务账户通常无权访问该目录。**
>
> 也可使用 `--xml_text` 直接提交XML内容，两种方式二选一。

```bash
ubdmctl vm create \
  --xml_path XML_PATH \
  [--upi UPI] \
  --npu_ids IDS
```

#### 参数说明

| 参数 | 是否必填 | 说明 |
| --- | --- | --- |
| `--xml_path` | 与 `--xml_text` 二选一 | 服务端可读取的基础XML文件路径。 |
| `--xml_text` | 与 `--xml_path` 二选一 | 基础XML文本。 |
| `--upi` | 否 | 十六进制用户隔离标识，取值范围为 `0x0001` ～ `0x0fff`，默认为 `0x0001`。 |
| `--npu_ids` | 否 | 指定NPU设备ID，多个ID使用逗号分隔。 |
| `--npu_count` | 否 | 自动选择的空闲NPU数量，支持 `1`、`2`、`4`、`8`、`16`。 |
| `--need_nic` | 否 | 是否同时申请配套智能网卡VFE，默认 `false`。为 `true` 时才允许传入 `--mac_list`、`--svlan`。 |
| `--mac_list` | 否 | 为每张 NPU 的配套网卡 VFE 指定 MAC 地址，按 NPU 顺序对应。多个地址使用逗号分隔（`--mac_list 02:00:00:00:00:01,02:00:00:00:00:02`），也可以用方括号形式（`--mac_list [02:00:00:00:00:01,02:00:00:00:00:02]`）。开启 `--need_nic` 时可选：省略则服务端为每张 VFE 随机生成一个本地管理 MAC；提供时不能为空数组，数量必须等于 NPU 数量，地址不能重复。 |
| `--svlan` | 否 | 写入每张配套网卡 VFE 的 S-VLAN ID，范围 `1`～`4094`，默认 `1`。 |
| `--cvm` | 否 | 启用 Arm CCA，默认 `false`。在支持 CCA 的 AArch64 环境中使用 `--cvm true`。 |
| `--affinity_policy` | 否 | 内存与NPU的亲和策略：`required`、`socket`、`preferred`。省略时保持原有设备选择行为。 |

参数要求：

- `--xml_path` 与 `--xml_text` 必须二选一。
- 请求NPU时，`--npu_ids` 与 `--npu_count` 二选一。
- 指定设备ID时，不允许重复，数量只能为1、2、4、8或16个。
- 创建普通虚拟机时，省略 `--npu_ids` 和 `--npu_count`，不要传入 `--npu_count 0`。
- `--need_nic true` 随NPU请求使用，不是独立申请网卡的入口。
- `--mac_list` 为可选，省略时服务端为每张配套VFE随机生成MAC；提供时地址数量等于NPU数量，且不能重复；显式传空数组（如 `--mac_list []`）会被服务端拒绝（422），不会随机生成。
- `--svlan` 为可选，范围 1 ～ 4094，省略时默认1；越界值会被服务端接口校验拒绝（422）。
- `--need_nic` 为 `false` 时不能传入 `--mac_list` 和 `--svlan`。

#### 基础XML要求

**aarch64 NPU直通虚拟机必配项**

在本文的部署环境中，无论通过 `--xml_path` 指定文件，还是通过 `--xml_text` 传入文本，都必须在基础XML中配置以下两项。ub-device-manager不会自动补充这些字段。

- 在 `<devices>` 下指定 `<emulator>/usr/bin/qemu-system-aarch64</emulator>`。当宿主机上存在多个QEMU版本时，该路径可确保libvirt使用支持UB直通的配套QEMU。
- 在 `<domain>` 下直接添加 `<seclabel type="none"></seclabel>`，与 `<devices>` 同级，关闭该虚拟机的libvirt安全标签限制。缺少此配置时，QEMU可能因无权访问 `/dev/ubmempfd` 而无法启动虚拟机。

普通虚拟机的基础XML应与宿主机架构匹配。aarch64 使用 `virt` 机型和 `system-serial` 串口，x86_64 使用 `q35` 机型和 `isa-serial` 串口，并删除 `<gic>`。固件、镜像及QEMU路径见[普通虚拟机创建指导](./vm_basics.md)第2.2节。

用户需要准备CPU、内存、NUMA、磁盘、固件和普通网络等配置。

输入XML不应包含已有的UB controller、UB hostdev或 `ubmem_vmmu` 参数，这些内容由组件自动补充。

虚拟机名称由XML中的 `<name>` 指定，无需额外传入名称参数。

#### 可选内存亲和策略

**策略概述**

`--affinity_policy` 根据虚拟机内存绑定的宿主NUMA选择NPU。

- 仅支持与 `--npu_count` 配合使用。
- 若与 `--npu_ids` 同传时，返回400。
- 若省略此参数，系统将保持原有选卡方式。

- **NPU亲和NUMA**：与该NPU具有亲和关系的宿主NUMA节点。
- **NPU亲和Socket**：该NPU亲和NUMA所属的宿主Socket。
- **虚拟机内存绑定NUMA集合 `N`**：虚拟机内存允许使用的所有宿主NUMA编号，重复编号只保留一次。
- **对应的Socket集合 `S`**：`N` 中各NUMA所属的Socket编号，重复编号只保留一次。

**策略选择规则**

| 策略 | 选择规则 |
| --- | --- |
| `required` | 仅选择**亲和NUMA属于集合 `N`** 的空闲NPU；满足条件的数量不足时失败。 |
| `socket` | 仅选择**亲和Socket属于集合 `S`** 的空闲NPU；满足条件的数量不足时失败。 |
| `preferred` | 优先选择**亲和Socket属于集合 `S`** 的空闲NPU，不足时从**亲和Socket不属于集合 `S`** 的其他空闲NPU补足；总量仍不足时失败。 |

> [!NOTE] 说明
> `preferred` 不额外优先选择亲和NUMA属于 `N` 的NPU。三种策略均不保证各NUMA或 Socket的 NPU数量均衡。

**XML配置要求**

**全部内存使用大页，并明确指定允许使用的宿主NUMA**（`placement='static'`、`mode='strict'`），支持多NUMA和跨Socket；暂不支持附加内存设备（`devices/memory`）。

请在基础XML的 `<domain>` 下添加或修改以下配置，并保存为 `/home/vm-affinity.xml`。以下示例使用2 MiB大页、宿主NUMA 1和 2（`N={1,2}`），请根据实际资源进行调整：

```xml
<memoryBacking>
  <hugepages>
    <page size='2' unit='MiB'/>
  </hugepages>
</memoryBacking>
<numatune>
  <memory mode='strict' placement='static' nodeset='1,2'/>
</numatune>
```

**多NUMA节点配置说明**

若分别配置了多个虚拟机NUMA节点的内存绑定：

- 单独的 `memnode` 设置优先于通用的 `memory` 设置。
- 此时，`N` 包含各部分内存允许使用的宿主NUMA编号。
- 注意区分：`numatune` 的 `nodeset` 表示宿主NUMA编号，而`hugepages/page` 的 `nodeset` 表示虚拟机内部的NUMA编号。

**使用示例**

按 `preferred` 策略自动选择4 张 NPU：

```bash
ubdmctl vm create \
  --xml_path /home/vm-affinity.xml \
  --upi 0x000f \
  --npu_count 4 \
  --affinity_policy preferred
```

同时指定 `--need_nic true` 时，仅从有空闲配套NIC_VFE的 NPU中选择。错误码参见[本文常见错误码](#7-常见错误码)。

#### 使用示例

- 使用指定NPU创建虚拟机：

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_ids 1-1
  ```

- 使用两张指定NPU创建虚拟机：

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_ids 1-1,1-2
  ```

- 自动选择8 张空闲NPU：

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_count 8
  ```

- 同时申请配套智能网卡VFE（MAC 按 NPU 顺序写入对应 VFE）：

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_count 2 \
    --need_nic true \
    --mac_list 02:00:00:00:00:01,02:00:00:00:00:02
  ```

- 创建不带NPU的普通虚拟机：

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f
  ```

- 创建后检查：

  ```bash
  virsh list --all
  ubdmctl npu list
  ```

### 4.2 删除虚拟机

#### 功能

按名称删除虚拟机。

对于NPU直通虚拟机，组件会停止运行中的虚拟机、取消定义，并解绑其bus instance下的相关UB设备。

#### 命令格式

```bash
ubdmctl vm delete VM_NAME
```

虚拟机名称是位置参数，不使用 `--name`。

#### 使用示例

删除名称为 `vm-base` 的虚拟机：

```bash
ubdmctl vm delete vm-base
```

检查结果：

```bash
virsh list --all
ubdmctl npu list
```

#### 注意事项

- 删除运行中的虚拟机会强制停止虚拟机，建议先保存业务数据，再执行 `ubdmctl vm delete`。
- 仅使用 `virsh` 取消虚拟机定义，不会调用UBSE释放设备绑定。

## 5. 调试输出

业务命令支持 `--verbose` 或 `-v`，用于显示请求参数和更详细的错误信息。

使用示例如下：

```bash
ubdmctl npu list --verbose
```

```bash
ubdmctl vm create \
  --xml_path /home/vm-base.xml \
  --upi 0x000f \
  --npu_ids 1-1 \
  --verbose
```

> [!NOTE] 说明
> `--verbose` 是具体业务命令的选项，应放在子命令后使用。

命令执行结果：

- 成功时显示成功提示。
- 失败时显示错误信息并返回非零退出码。

## 6. 两种虚拟机操作方式

### 6.1 自动创建与删除

使用 `ubdmctl npu list` 查看设备，使用 `ubdmctl vm create` 创建虚拟机，使用 `ubdmctl vm delete` 删除虚拟机并解绑设备。参数和示例参见[虚拟机管理命令](#4-虚拟机管理命令)。

### 6.2 手动绑定与创建

适用于需自行配置UB XML的场景，操作流程如下：

1. 使用 `ubdmctl npu bind` 申请并绑定设备。
2. 保存返回的bus instance GUID、设备GUID和映射参数。
3. 根据返回信息，手动补充基础XML配置。
4. 使用 `virsh define` 和 `virsh start` 定义并启动虚拟机。
5. 不再使用时，先停止虚拟机、取消定义，再执行 `ubdmctl npu unbind` 解绑设备。

> [!NOTE] 说明
> 
> - 手动绑定后的设备，不要再次通过 `ubdmctl vm create` 请求创建。
> - 已经补充UB配置的XML，不要提交给自动创建接口。

绑定回显字段与XML的对应关系、UB直通设备和SMBIOS Type 131的配置，以及手动创建步骤见[NPU直通虚拟机XML配置指南](./npu_passthrough_xml.md)。由组件自动创建的流程见[快速开始](./quick_start.md)。

## 7. 常见错误码

命令失败时会显示服务端返回的错误码和错误信息，并以非零退出码结束。

| 错误码 | 说明 |
| --- | --- |
| 400 | 业务参数、XML结构或内存绑定格式不符合要求，例如亲和策略与 `npu_ids` 同传、缺少 `npu_count`、缺少大页或内存绑定、绑定模式不受支持、`nodeset` 格式错误。 |
| 422 | 请求参数类型、格式或枚举值校验失败。 |
| 500 | 未被单独转换的内部错误。 |
| 503 | NPU亲和拓扑信息不可用。 |
| 531 | 虚拟机删除失败。 |
| 532 | libvirt连接失败。 |
| 533 | 虚拟机信息查询失败。 |
| 534 | 设备解绑失败。 |
| 543 | XML构造相关错误或Type 131获取失败。 |
| 544 | 虚拟机定义或启动失败。 |
| 545 | 设备选择失败，包括符合亲和策略的空闲NPU不足、指定设备不存在或已绑定，以及XML内存绑定引用了宿主不存在的NUMA（需修正XML）。申请配套网卡时，没有空闲的配套NIC VFE或无法确定NPU与NIC PFE、VFE的对应关系也会返回此错误码。 |
| 546 | 绑定设备前，服务端无法判断是否需要检查H2N链路。 |
| 547 | 创建虚拟机时，配置NIC VFE前的H2N链路检查失败，例如链路未在规定时间内达到稳定健康状态。单独绑定NPU时不执行此检查。 |
| 548 | 指定bus instance下未找到可解绑设备。 |
| 549 | 配置NIC VFE失败，例如写入MAC地址或设置 S-VLAN ID 失败。 |
