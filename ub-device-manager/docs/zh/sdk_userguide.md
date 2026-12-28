# ub-device-manager Python SDK使用指南

## 1. 简介

ub-device-manager提供Python SDK，进行虚拟机创建和NPU设备管理。

SDK包路径：

```output
ub_device_manager.ub_dm_sdk
```

本文介绍以下接口：

| 接口 | 作用 |
| --- | --- |
| `get_host_npu_device()` | 查询本机NPU设备信息及绑定状态。 |
| `bind_npu_device()` | 申请NPU对应的UB VFE（Virt Function Entity，虚拟功能实体），并绑定到bus instance。 |
| `unbind_npu_device()` | 解绑指定bus instance下的相关UB设备。 |
| `create_vm()` | 根据基础XML和设备需求，定义并启动虚拟机。 |
| `delete_vm()` | 删除虚拟机，并解绑其关联的UB设备。 |

SDK使用同步调用方式。函数调用会等待服务端返回结果，不会返回后台任务ID。

普通用户可以直接使用 `create_vm()` 和 `delete_vm()` 完成虚拟机创建与删除，无需提前单独绑定设备。

`bind_npu_device()` 和 `unbind_npu_device()` 适用于需要自行配置UB XML或集成自定义设备管理流程的开发者。

## 2. 使用前提

- 已部署启动ub-device-manager。
- 调用程序使用Python 3.11，且能够导入SDK。
- 调用用户具有SDK文件和服务Socket的访问权限。

检查SDK是否可导入：

```bash
python3.11 -c "import ub_device_manager.ub_dm_sdk; print('SDK available')"
```

## 3. 创建客户端

```python
from ub_device_manager.ub_dm_sdk import UbDeviceManagerClient

client = UbDeviceManagerClient(
    uds_path="/var/run/ub_device_manager/ub_device_manager.sock",
    timeout=1200.0,
)
```

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `uds_path` | 默认Socket路径 | 服务端Unix Domain Socket路径。 |
| `timeout` | `10.0` | HTTP请求超时配置，单位为秒。创建、删除等耗时操作可适当调大。 |

未显式指定 `uds_path` 时，SDK优先使用环境变量 `UBDM_UDS_PATH`，否则使用默认路径。

以下示例均复用上述 `client`。

## 4. NPU管理接口

### 4.1 查询NPU

#### 接口

```python
get_host_npu_device(client=None)
```

#### 示例

```python
from ub_device_manager.ub_dm_sdk import get_host_npu_device

devices = get_host_npu_device(client=client)

for device in devices:
    print(device.id, device.guid, device.bus_guid)
```

返回 `NpuDeviceInfo` 对象列表：

| 字段 | 说明 |
| --- | --- |
| `id` | NPU设备ID。 |
| `guid` | 对应的UB设备GUID。 |
| `bus_guid` | 已绑定的bus instance GUID；未绑定时可能为 `None` 或空字符串。 |

> [!NOTE] 说明
> 创建或绑定时，使用本接口返回的设备ID，不要直接使用npu-smi中的设备编号。

### 4.2 绑定NPU

#### 接口

```python
bind_npu_device(
    upi="0x0001",
    ids=None,
    count=None,
    need_nic=False,
    client=None,
    *,
    mac_list=None,
    svlan=None,
)
```

#### 参数

| 参数 | 是否必填 | 说明 |
| --- | --- | --- |
| `upi` | 否 | 十六进制用户隔离标识，取值范围为 `0x0001` ～ `0x0fff`，默认为 `0x0001`。 |
| `ids` | 与 `count` 二选一 | 设备ID字符串列表，不允许重复。 |
| `count` | 与 `ids` 二选一 | 自动选择的空闲NPU数量，支持1、2、4、8、16。 |
| `need_nic` | 否 | 是否同时申请配套Hi1825网卡VFE，默认 `False`。为 `True` 时才允许传入 `mac_list`、`svlan`。 |
| `client` | 否 | 客户端对象；省略时使用默认客户端。 |
| `mac_list` | 否 | 为每张NPU的配套网卡VFE指定MAC地址，按NPU顺序对应。开启 `need_nic` 时可选：省略则服务端为每张VFE随机生成一个本地管理MAC；提供时不能为空列表，数量必须等于NPU数量，地址不能重复。 |
| `svlan` | 否 | 写入每张配套网卡VFE的 S-VLAN ID，范围 1 ～ 4094，默认 `None`（服务端按 1 处理）。 |

> [!NOTE] 说明
> 
> - 指定ID时，数量也只能为1、2、4、8或16 个。
> - `need_nic=True` 时，服务端绑定成功后立即为配套NIC_VFE写入MAC地址（来自 `mac_list`，未提供时随机生成）并设置 `svlan`；失败时清除已写入的配置并释放本次绑定的设备。

#### 示例

申请两张指定NPU，并申请配套Hi1825网卡VFE：

```python
from ub_device_manager.ub_dm_sdk import bind_npu_device

tid, uba, size, bus_guid, devices = bind_npu_device(
    upi="0x000f",
    ids=["1-1", "1-2"],
    need_nic=True,
    mac_list=["02:00:00:00:00:01", "02:00:00:00:00:02"],
    client=client,
)

print("tid:", tid)
print("uba:", uba)
print("size:", size)
print("bus_guid:", bus_guid)

for device in devices:
    print(device.id, device.guid, device.type)
```

按数量自动选择：

```python
tid, uba, size, bus_guid, devices = bind_npu_device(
    upi="0x000f",
    count=8,
    client=client,
)
```

#### 返回值

按以下顺序返回元组：

```text
(tid, uba, size, bus_guid, devices)
```

| 返回值 | 说明 |
| --- | --- |
| `tid`、`uba`、`size` | 用于补充虚拟机XML的设备映射参数。 |
| `bus_guid` | 本次分配的bus instance GUID。 |
| `devices` | `BoundUbDevice` 对象列表，每项包含 `id`、`guid`、`type`。 |

> [!NOTE] 说明
> 该接口不创建虚拟机。调用成功后，应保存返回信息，用于手动配置XML和后续解绑。

### 4.3 解绑NPU

#### 接口

```python
unbind_npu_device(bus_guid, client=None)
```

#### 示例

```python
from ub_device_manager.ub_dm_sdk import unbind_npu_device

unbind_npu_device(
    bus_guid="BUS_GUID",
    client=client,
)
```

将`BUS_GUID` 替换为绑定时返回的实际值。

该函数成功时返回 `None`。

解绑范围按bus instance确定，不是按单个NPU ID确定。解绑前，应确认相关设备不再被运行中的虚拟机使用。

## 5. 虚拟机管理接口

### 5.1 创建虚拟机

**aarch64 NPU直通虚拟机必配项**

在本文的部署环境中，无论通过 `xml_path` 指定文件，还是通过 `xml_text` 传入文本，都必须在基础XML中配置以下两项。ub-device-manager不会自动补充这些字段。

- 在 `<devices>` 下指定 `<emulator>/usr/bin/qemu-system-aarch64</emulator>`。当宿主机上存在多个QEMU版本时，该路径可确保libvirt使用支持UB直通的配套QEMU。
- 在 `<domain>` 下直接添加 `<seclabel type="none"></seclabel>`，与 `<devices>` 同级，关闭该虚拟机的libvirt安全标签限制。缺少此配置时，QEMU可能因无权访问 `/dev/ubmempfd` 而无法启动虚拟机。

普通虚拟机的基础XML应与宿主机架构匹配。aarch64 使用 `virt` 机型和 `system-serial` 串口，x86_64 使用 `q35` 机型和 `isa-serial` 串口，并删除 `<gic>`。固件、镜像及QEMU路径见[普通虚拟机创建指导](./vm_basics.md)第2.2节。

#### 接口

> [!NOTE] 说明
>
> 建议优先使用 `xml_path` 指定宿主机上XML文件的绝对路径，例如 `/home/vm-base.xml`。相对路径以服务进程的工作目录为准。
>
> XML文件可存放在任意目录，但 `ub-device-manager` 服务账户需对各级目录有执行权限，对文件有读取权限。**请勿指定 `/root` 下的文件，服务账户通常无权访问该目录。**
>
> 也可使用 `xml_text` 直接提交XML内容，两种方式二选一。

```python
create_vm(
    upi="0x0001",
    xml_text=None,
    xml_path=None,
    need_nic=False,
    npu_ids=None,
    npu_count=None,
    client=None,
    *,
    affinity_policy=None,
    mac_list=None,
    svlan=None,
)
```

#### 参数

参数说明：

| 参数 | 是否必填 | 说明 |
| --- | --- | --- |
| `upi` | 否 | 十六进制用户隔离标识，取值范围为 `0x0001` ～ `0x0fff`，默认为 `0x0001`。 |
| `xml_text` | 与 `xml_path` 二选一 | 基础XML文本。 |
| `xml_path` | 与 `xml_text` 二选一 | 服务端可读取的基础XML文件路径。 |
| `need_nic` | 否 | 是否同时申请配套Hi1825网卡VFE。为 `True` 时才允许传入 `mac_list`、`svlan`。 |
| `mac_list` | 否 | 为每张NPU的配套网卡VFE指定MAC地址，按NPU顺序对应。开启 `need_nic` 时可选：省略则服务端为每张VFE随机生成一个本地管理MAC；提供时不能为空列表，数量必须等于NPU数量，地址不能重复。 |
| `svlan` | 否 | 写入每张配套网卡VFE的 S-VLAN ID，范围 1 ～ 4094，默认 `None`（服务端按 1 处理）。 |
| `npu_ids` | 否 | NPU设备ID字符串列表。 |
| `npu_count` | 否 | 自动选择的NPU数量，支持 1、2、4、8、16。 |
| `client` | 否 | 客户端对象。 |
| `affinity_policy` | 否 | 内存与NPU的亲和策略：`"required"`、`"socket"`、`"preferred"`；默认 `None`，保持原有设备选择行为。 |

参数要求：

- `xml_text` 与 `xml_path` 必须二选一。
- 请求NPU时，`npu_ids` 与 `npu_count` 二选一。
- 指定设备ID时，不允许重复，数量只能为1、2、4、8或16个。
- 创建普通虚拟机时，省略 `npu_ids` 和 `npu_count`。
- `need_nic=True` 时必须请求NPU。`mac_list` 为可选：省略时服务端为每张配套VFE随机生成MAC；提供时每个元素为 `xx:xx:xx:xx:xx:xx` 形式的单播MAC地址，数量等于NPU数量且不重复。显式传入空列表会在SDK请求模型处抛 `ValidationError`，不会触发随机生成。`need_nic=False` 时不能传入 `mac_list` 和 `svlan`。
- `svlan` 为可选，范围 1 ～ 4094，省略时默认1；SDK请求模型按该范围校验，越界抛 `ValidationError`。
- `affinity_policy` 仅支持与 `npu_count` 配合使用；与 `npu_ids` 同时传入（包括空列表），或未指定 `npu_count` 时，服务端返回400。
- 输入基础XML不应包含已有的UB controller、UB hostdev或 `ubmem_vmmu` 参数。

#### 可选内存亲和策略

**核心概念定义**

下面先说明策略里用到的几个名称：

- **NPU亲和NUMA**：与该NPU具有亲和关系的宿主NUMA节点。
- **NPU亲和Socket**：该NPU亲和NUMA所属的宿主Socket。
- **虚拟机内存绑定NUMA集合 `N`**：虚拟机内存允许使用的所有宿主NUMA编号，由XML的内存绑定配置确定。重复编号只保留一次。
- **虚拟机内存绑定NUMA集合对应的Socket集合 `S`**：`N` 里的每个NUMA都有所属的Socket。把这些Socket编号放在一起，重复编号只保留一次，就得到 `S`。

示例：

XML配置允许虚拟机内存使用宿主NUMA 1、2，那么 `N={1,2}`；如果NUMA 1属于Socket 0、NUMA 2属于Socket 1，那么 `S={0,1}`。

策略判断的是每张待选NPU的亲和NUMA或亲和Socket是否属于上述集合。

**策略选择规则**

| 策略 | 选择规则 |
| --- | --- |
| `required` | 仅选择**亲和NUMA属于虚拟机内存绑定NUMA集合 `N`** 的空闲NPU；满足条件的NPU数量不足 `npu_count` 时失败。 |
| `socket` | 仅选择**亲和Socket属于虚拟机内存绑定NUMA集合对应的Socket集合 `S`** 的空闲NPU；满足条件的NPU数量不足 `npu_count` 时失败。 |
| `preferred` | 优先选择**亲和Socket属于集合 `S`** 的空闲NPU；数量不足时，再从**亲和Socket不属于集合 `S`** 的其他空闲NPU中补足；全部空闲NPU仍不足 `npu_count` 时失败。 |

集合用于判断每张NPU是否符合条件，不要求从集合中的每个NUMA或Socket都分配NPU。

> [!NOTE] 说明
> 
> - `preferred` 在亲和Socket属于集合 `S` 的候选中，不再按NPU的亲和NUMA是否属于集合 `N` 增加优先级。
> 自动选卡时，各优先级内按UBSE（UB Service Core Engine）设备ID字符串升序选择。
> 指定 `npu_ids` 时应省略 `affinity_policy`，按原有流程使用指定设备。
> 省略 `affinity_policy` 或传入 `None` 时，不执行新增的内存亲和XML检查和拓扑读取，自动选卡仍按库存顺序进行。

**使用前提与约束**

- 虚拟机的全部内存都必须使用大页，通过 `memoryBacking/hugepages` 配置。
- 通过 `numatune` 指定虚拟机内存允许使用的宿主NUMA，采用 `placement='static'` 和 `mode='strict'` 配置。允许使用一个或多个宿主NUMA，也支持跨Socket。
- 启用亲和策略时，XML中不能包含 `<devices>` 下的 `<memory>` 附加内存设备（如DIMM、virtio-mem）。

示例：

在基础XML中添加或修改以下两个与 `<cpu>` 同级的配置段，并保存为 `/home/vm-affinity.xml`。这是配置片段，需要保留基础XML的其他内容，并根据宿主资源调整大页大小和NUMA编号：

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

**集合N的确定规则**

上例允许虚拟机内存使用宿主NUMA 1、2，因此 `N={1,2}`。即使虚拟机内部没有配置NUMA划分，也可以这样绑定宿主NUMA。

虚拟机内部也可以划分为多个NUMA节点，每个节点关联一部分虚拟机内存。虚拟机内部的NUMA编号和宿主NUMA编号要分开看。

为这些节点分别配置内存绑定时，按以下规则确定 `N`：

1. 对虚拟机内部的每个NUMA节点，如果有对应的 `numatune/memnode` 配置，就使用这项配置中的宿主NUMA编号。
2. 没有单独的 `memnode` 配置时，使用 `numatune/memory` 中的宿主NUMA编号。
3. 把各部分内存允许使用的宿主NUMA编号合在一起，重复编号只保留一次，就得到 `N`。

示例：

一部分内存允许使用宿主NUMA `0,1`，另一部分允许使用 `1,2`，那么 `N={0,1,2}`。

> [!NOTE] 说明
> 
> `hugepages/page` 的 `nodeset` 填写虚拟机内部的NUMA编号。
> `numatune` 的 `nodeset` 填写宿主NUMA编号。
> 组件根据集合 `N` 选择NPU，不保证各NUMA的内存分配比例或NPU数量均衡。

同时传入 `need_nic=True` 时，自动选卡会先排除没有空闲配套NIC_VFE的NPU，再执行亲和筛选。

**错误码说明**

- 400：亲和策略与 `npu_ids` 同传、缺少 `npu_count`，或XML的大页、内存绑定格式和模式不符合要求时返回400。
- 422：参数类型、取值范围（如 `svlan` 越界）或策略枚举值不合法返回422。
- 503：亲和拓扑读取失败返回503。
- 545：符合策略的空闲NPU不足，或XML内存绑定引用了宿主不存在的NUMA时，当前返回545。此情况需要核对并修改XML中的宿主NUMA编号。

#### 示例

1. 使用指定NPU创建虚拟机：

    ```python
    from ub_device_manager.ub_dm_sdk import create_vm

    result = create_vm(
        upi="0x000f",
        xml_path="/home/vm-base.xml",
        npu_ids=["1-1", "1-2"],
        client=client,
    )

    print(result)
    ```

2. 自动选择2个NPU，并申请配套Hi1825网卡（MAC按NPU顺序写入对应VFE）：

    ```python
    result = create_vm(
        upi="0x000f",
        xml_path="/home/vm-base.xml",
        npu_count=2,
        need_nic=True,
        mac_list=["02:00:00:00:00:01", "02:00:00:00:00:02"],
        client=client,
    )
    ```

3. 使用XML文本：

    ```python
    from pathlib import Path

    xml_text = Path("/home/vm-base.xml").read_text(encoding="utf-8")

    result = create_vm(
        upi="0x000f",
        xml_text=xml_text,
        npu_count=2,
        client=client,
    )
    ```

4. 创建普通虚拟机：

    ```python
    result = create_vm(
        upi="0x000f",
        xml_path="/home/vm-base.xml",
        client=client,
    )
    ```

5. 使用本节准备的 `/home/vm-affinity.xml`，按 `preferred` 策略自动选择4个NPU；`client` 沿用前文设置了较长超时的客户端：

    ```python
    result = create_vm(
        upi="0x000f",
        xml_path="/home/vm-affinity.xml",
        npu_count=4,
        affinity_policy="preferred",
        client=client,
    )
    ```

6. 成功时返回字典：

    ```python
    {"msg": "Create VM successfully"}
    ```

### 5.2 删除虚拟机

#### 接口

```python
delete_vm(vm_name, client=None)
```

#### 示例

```python
from ub_device_manager.ub_dm_sdk import delete_vm

result = delete_vm(
    vm_name="vm-base",
    client=client,
)

print(result)
```

当前实现返回服务端解析后的响应：

```python
{"msg": "Deleted vm-base successfully."}
```

删除运行中的虚拟机会强制停止虚拟机。删除会取消定义并解绑相关UB设备，但不删除磁盘文件。

## 6. 使用说明

- `ids`、`npu_ids` 使用Python字符串列表，不使用逗号拼接的单个字符串。
- `need_nic` 使用Python布尔值 `True` 或 `False`。
- 手动绑定设备后，使用返回信息配置XML，并通过libvirt创建虚拟机；不要再请求自动创建接口分配同一设备。

申请配套网卡（`need_nic=True`）时，若服务端返回以下错误码，SDK会抛出 `httpx.HTTPStatusError`。可通过异常的 `response.status_code` 查看错误码。

| 状态码 | 说明 |
| --- | --- |
| 545 | 设备选择失败，例如没有空闲的配套NIC VFE，或无法确定NPU与NIC PFE、VFE的对应关系。 |
| 546 | 绑定设备前，服务端无法判断是否需要检查H2N链路。 |
| 547 | 创建虚拟机时，配置NIC VFE前的H2N链路检查失败，例如链路未在规定时间内达到稳定健康状态。单独绑定NPU时不执行此检查。 |
| 549 | 配置NIC VFE失败，例如写入MAC地址或设置 S-VLAN ID 失败。 |
