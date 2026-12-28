# ub-device-manager HTTP API使用指南

## 1. 简介

ub-device-manager通过本机Unix Domain Socket提供HTTP API，用于虚拟机和NPU设备管理。

默认Socket路径：

```text
/var/run/ub_device_manager/ub_device_manager.sock
```

当前接口不监听TCP端口。示例中的 `http://localhost` 只是HTTP请求中的逻辑地址，实际连接通过Unix Domain Socket建立。

本文将会介绍以下业务接口：

| 方法 | 路径 | 作用 |
| --- | --- | --- |
| GET | `/npu` | 查询本机NPU设备信息。 |
| POST | `/npu/bind` | 申请并绑定NPU对应的UB设备。 |
| POST | `/npu/unbind` | 解绑指定bus instance下的相关设备。 |
| POST | `/vm/create` | 定义并启动虚拟机。 |
| DELETE | `/vm/{name}` | 删除虚拟机并解绑相关UB设备。 |

## 2. 调用前提

- 已启动ub-device-manager。
- 调用用户具有Socket访问权限。
- 已完成UBSE（UB Service Core Engine）、libvirt及相关驱动环境的部署。

本文使用curl演示调用。curl需要支持 `--unix-socket`。

示例使用 `--noproxy '*'`，使本机UDS请求不经过网络代理。

创建、绑定、删除等操作会等待服务端执行结果，不返回后台任务ID。

## 3. 查询NPU

### 接口

```text
GET /npu
```

无请求参数。

### 调用示例

```bash
curl --noproxy '*' \
  --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
  http://localhost/npu
```

### 成功响应

HTTP状态码为 `200`，响应体为数组。以下仅为格式示例：

```json
[
  {
    "id": "1-1",
    "guid": "cc08-a002-0-2-000000-000000e70e940189",
    "bus_guid": ""
  }
]
```

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `id` | string | NPU设备ID。 |
| `guid` | string | 对应的UB设备GUID。 |
| `bus_guid` | string或null | 已绑定的bus instance GUID；未绑定时可能为空字符串或null。 |

请求设备时使用 `id`，不要直接使用npu-smi中的设备编号。

## 4. 绑定NPU

### 接口

```text
POST /npu/bind
```

### 请求参数

| 参数 | JSON类型 | 是否必填 | 说明 |
| --- | --- | --- | --- |
| `upi` | string | 否 | 十六进制用户隔离标识，取值范围为 `0x0001` ～ `0x0fff`，默认为 `0x0001`。 |
| `ids` | array[string] | 与 `count` 二选一 | 设备ID列表，不允许重复。 |
| `count` | integer | 与 `ids` 二选一 | 自动选择的空闲NPU数量，支持1、2、4、8、16。 |
| `need_nic` | boolean | 否 | 是否同时申请配套Hi1825网卡VFE，默认false。为true时才允许传入 `mac_list`、`svlan`。 |
| `mac_list` | array[string] | 否 | 为每张NPU的配套网卡VFE指定MAC地址，按NPU顺序对应。开启 `need_nic` 时可选：省略则服务端为每张VFE随机生成一个本地管理MAC；提供时不能为空数组，数量必须等于NPU数量，地址不能重复。 |
| `svlan` | integer | 否 | 写入每张配套网卡VFE的 S-VLAN ID，范围 1 ～ 4094，默认1。开启 `need_nic` 时生效。 |

指定 ID 时，数量也只能为 1、2、4、8 或 16 个。

- `svlan` 为可选，范围 1 ～ 4094（省略时默认 1）；越界值在接口参数校验阶段返回 422。
- `mac_list` 为可选：省略时随机生成；显式传入空数组 `[]` 会在接口参数校验阶段返回 422，不会触发随机生成。

`need_nic` 为true时，服务端在绑定设备成功后按NPU顺序为每张配套NIC_VFE写入MAC地址（来自 `mac_list`，未提供时随机生成），并设置 `svlan`；任一步失败会清除已写入的VFE配置并释放本次绑定的设备，返回549。

### 调用示例

1. 申请两张指定NPU，并申请配套智能网卡VFE：

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "upi": "0x000f",
        "ids": ["1-1", "1-2"],
        "need_nic": true,
        "mac_list": ["02:00:00:00:00:01", "02:00:00:00:00:02"]
      }' \
      http://localhost/npu/bind
    ```

2. 按数量自动选择：

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "upi": "0x000f",
        "count": 8
      }' \
      http://localhost/npu/bind
    ```

### 成功响应

HTTP状态码为 `200`，响应体为对象：

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `tid` | integer | 用于虚拟机XML的设备映射参数。 |
| `uba` | integer | 用于虚拟机XML的设备映射参数。 |
| `size` | integer | 用于虚拟机XML的映射大小参数。 |
| `bus_guid` | string | 本次分配的bus instance GUID。 |
| `devices` | array[object] | 已绑定的设备列表。 |

`devices` 中每个对象包含：

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `id` | string | 设备ID。 |
| `guid` | string | 设备对应的UB GUID。 |
| `type` | string | 设备类型，例如 `NPU`、`NIC_VFE`。 |

该接口通过UBSE创建、分配并绑定相关VFE，但不创建虚拟机。调用方应保存返回信息，用于手动配置XML和后续解绑。

## 5. 解绑NPU

### 接口

```text
POST /npu/unbind
```

### 请求参数

| 参数 | 类型 | 是否必填 | 说明 |
| --- | --- | --- | --- |
| `bus_guid` | string | 是 | 绑定时返回的bus instance GUID，不能为空。 |

### 调用示例

将 `BUS_GUID` 替换为实际值：

```bash
curl --noproxy '*' \
  --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
  -X POST \
  -H 'Content-Type: application/json' \
  -d '{
    "bus_guid": "BUS_GUID"
  }' \
  http://localhost/npu/unbind
```

### 成功响应

```json
{
  "msg": "Unbind NPU devices successfully"
}
```

> [!NOTE] 说明
> 该接口按bus instance解绑相关设备，不会自动停止虚拟机或取消定义。调用前应确认设备不再被运行中的虚拟机使用。

## 6. 创建虚拟机

**aarch64 NPU直通虚拟机必配项**

在本文的部署环境中，无论通过 `xml_path` 指定文件，还是通过 `xml_text` 传入文本，都必须在基础XML中配置以下两项。ub-device-manager不会自动补充这些字段。

- 在 `<devices>` 下指定 `<emulator>/usr/bin/qemu-system-aarch64</emulator>`。当宿主机上存在多个QEMU版本时，该路径可确保libvirt使用支持UB直通的配套QEMU。
- 在 `<domain>` 下直接添加 `<seclabel type="none"></seclabel>`，与 `<devices>` 同级，关闭该虚拟机的libvirt安全标签限制。缺少此配置时，QEMU可能因无权访问 `/dev/ubmempfd` 而无法启动虚拟机。

普通虚拟机的基础XML应与宿主机架构匹配。aarch64 使用 `virt` 机型和 `system-serial` 串口，x86_64 使用 `q35` 机型和 `isa-serial` 串口，并删除 `<gic>`。固件、镜像及QEMU路径见[普通虚拟机创建指导](./vm_basics.md)第2.2节。

### 接口

```text
POST /vm/create
```

### 请求参数

> [!NOTE] 说明
>
> 建议优先使用 `xml_path` 指定宿主机上XML文件的绝对路径，例如 `/home/vm-base.xml`。相对路径以服务进程的工作目录为准。
>
> XML文件可存放在任意目录，但 `ub-device-manager` 服务账户需对各级目录有执行权限，对文件有读取权限。**请勿指定 `/root` 下的文件，服务账户通常无权访问该目录。**
>
> 也可使用 `xml_text` 直接提交XML内容，两种方式二选一。

参数说明：

| 参数 | JSON类型 | 是否必填 | 说明 |
| --- | --- | --- | --- |
| `xml_path` | string | 与 `xml_text` 二选一 | 服务端可读取的基础XML文件路径。 |
| `xml_text` | string | 与 `xml_path` 二选一 | 基础XML文本。 |
| `upi` | string | 否 | 十六进制用户隔离标识，取值范围为 `0x0001` ～ `0x0fff`，默认为 `0x0001`。 |
| `npu_ids` | array[string] | 否 | 指定设备ID列表。 |
| `npu_count` | integer | 否 | 自动选择的NPU数量，支持1、2、4、8、16。 |
| `need_nic` | boolean | 否 | 是否同时申请配套智能网卡VFE，默认false。 |
| `mac_list` | array[string] | 否 | 为每张NPU的配套网卡VFE指定MAC地址，按NPU顺序对应：第1个地址写给第1张NPU的VFE，第2个写给第2张，依此类推。开启 `need_nic` 时可选：省略则服务端为每张VFE随机生成一个本地管理MAC；提供时不能为空数组，数量必须等于NPU数量，地址不能重复。 |
| `svlan` | integer | 否 | 写入每张配套网卡VFE的 S-VLAN ID，范围 1 ～ 4094，默认1。开启 `need_nic` 时生效。 |
| `affinity_policy` | string或null | 否 | 内存与NPU的亲和策略：`required`、`socket`、`preferred`。省略或传null时保持原有设备选择行为。 |

参数要求：

- XML文本和路径必须二选一。
- 请求NPU时，`npu_ids` 与 `npu_count` 二选一。
- 指定ID时，不允许重复，数量只能为1、2、4、8或16个。
- 创建普通虚拟机时，省略 `npu_ids` 和 `npu_count`，不要传入0。
- 基础XML不应包含已有的UB controller、UB hostdev或 `ubmem_vmmu` 参数。
- `affinity_policy` 仅支持与 `npu_count` 配合使用，要求全部内存使用大页，并显式采用 `static`、`strict` 宿主内存绑定，支持多个NUMA和跨Socket。
- 使用亲和策略时，只要 `npu_ids` 不为 `null`（包括空列表），或未指定 `npu_count`，服务端直接返回400。
- `need_nic` 为 true 时必须请求 NPU（`npu_ids` 或 `npu_count`）。
- `mac_list` 为可选：省略时服务端为每张配套VFE随机生成一个本地管理MAC；提供时每个元素为 `xx:xx:xx:xx:xx:xx` 形式的单播MAC地址（不能是广播、组播或全 0 地址），数量与NPU数量一致且不重复；不区分大小写。
- 显式传入空数组 `"mac_list": []` 会在接口参数校验阶段返回422，不会触发随机生成；只有省略该字段才会随机生成。
- `svlan` 为可选，范围 1 ～ 4094，省略时默认1；越界值在接口参数校验阶段返回422。
- `need_nic` 为 false 时不允许传入 `mac_list` 和 `svlan`（包括空列表）。

### 可选内存亲和策略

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
| `preferred` |<ol><li> 优先选择**亲和Socket属于集合 `S`** 的空闲NPU。</li><li>数量不足时，再从**亲和Socket不属于集合 `S`** 的其他空闲NPU中补足。</li><li>全部空闲NPU仍不足 `npu_count` 时失败。</li></ol> |

集合用于判断每张NPU是否符合条件，不要求从集合中的每个NUMA或Socket都分配NPU。

> [!NOTE] 说明
> 
> - `preferred` 在亲和Socket属于集合 `S` 的候选中，不再按NPU的亲和NUMA是否属于集合 `N` 增加优先级。
> - 自动选卡时，各优先级内按UBSE设备ID字符串升序选择。
> - 指定 `npu_ids` 时，应省略 `affinity_policy`，按原有流程使用指定设备。
> - 省略 `affinity_policy` 或传入 `null` 时，不执行新增的内存亲和XML检查和拓扑读取，自动选卡仍按库存顺序进行。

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

一部分内存允许使用宿主NUMA `0,1`，另一部分允许使用 `1,2`。合并去重后， `N={0,1,2}`。
> [!NOTE] 说明
> 
> `hugepages/page` 的 `nodeset` 填写虚拟机内部的NUMA编号。
> `numatune` 的 `nodeset` 填写宿主NUMA编号。
> 组件根据集合 `N` 选择NPU，不保证各NUMA的内存分配比例或NPU数量均衡。

同时传入 `need_nic=true` 时，自动选卡会先排除没有空闲配套NIC_VFE的NPU，再执行亲和筛选。

**错误码说明**

- 400：亲和策略与 `npu_ids` 同传、缺少 `npu_count`，或XML的大页、内存绑定格式和模式不符合要求时返回400。
- 422：参数类型、取值范围（如 `svlan` 越界）或策略枚举值不合法返回422。
- 503：亲和拓扑读取失败返回503。
- 545：符合策略的空闲NPU不足，或XML内存绑定引用了宿主不存在的NUMA时，当前返回545。此情况需要核对并修改XML中的宿主NUMA编号。完整状态码见[本文常见状态码](#82-常见状态码)。

### 调用示例

1. 使用指定NPU创建虚拟机：

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "xml_path": "/home/vm-base.xml",
        "upi": "0x000f",
        "npu_ids": ["1-1", "1-2"]
      }' \
      http://localhost/vm/create
    ```

2. 自动选择2张NPU，并申请配套智能网卡（MAC按NPU 顺序写入对应VFE）：

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "xml_path": "/home/vm-base.xml",
        "upi": "0x000f",
        "npu_count": 2,
        "need_nic": true,
        "mac_list": ["02:00:00:00:00:01", "02:00:00:00:00:02"]
      }' \
      http://localhost/vm/create
    ```

3. 创建普通虚拟机：

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "xml_path": "/home/vm-base.xml",
        "upi": "0x000f"
      }' \
      http://localhost/vm/create
    ```

4. 使用本节准备的 `/home/vm-affinity.xml`，按 `preferred` 策略自动选择4张NPU：

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "xml_path": "/home/vm-affinity.xml",
        "upi": "0x000f",
        "npu_count": 4,
        "affinity_policy": "preferred"
      }' \
      http://localhost/vm/create
    ```

5. 使用 `xml_text` 时，将完整XML作为JSON字符串传入，并正确转义其中的双引号和换行。

### 成功响应

```json
{
  "msg": "Create VM successfully"
}
```

接口完成设备分配、绑定、XML补充及libvirt定义和启动。虚拟机名称由基础XML中的 `<name>` 指定。

## 7. 删除虚拟机

### 接口

```text
DELETE /vm/{name}
```

### 路径参数

| 参数 | 类型 | 说明 |
| --- | --- | --- |
| `name` | string | 虚拟机名称。 |

### 调用示例

```bash
curl --noproxy '*' \
  --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
  -X DELETE \
  http://localhost/vm/vm-base
```

### 成功响应

```json
{
  "msg": "Deleted vm-base successfully."
}
```

删除运行中的虚拟机会强制停止虚拟机。接口会取消定义并解绑相关UB设备，但不删除磁盘文件。

## 8. 响应与错误处理

### 8.1 查看状态码和响应头

curl增加 `-i`，可以同时查看HTTP状态码、响应头和响应体：

```bash
curl --noproxy '*' \
  --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
  -i \
  http://localhost/npu
```

请求通常包含以下响应头：

| 响应头 | 说明 |
| --- | --- |
| `X-Request-ID` | 请求标识，可用于关联服务端日志。 |
| `X-Process-Time` | 服务端处理耗时，单位为秒。 |

> [!NOTE] 说明
> curl默认不会仅因HTTP 4xx/5xx状态而返回失败退出码。

### 8.2 常见状态码

| 状态码 | 说明 |
| --- | --- |
| 200 | 操作成功。 |
| 400 | 业务参数、XML结构或内存绑定格式不符合要求，例如亲和策略与 `npu_ids` 同传、缺少 `npu_count`、缺少大页或内存绑定、绑定模式不受支持、`nodeset` 格式错误。 |
| 422 | 请求参数类型、格式、取值范围（如 `svlan` 越界）或枚举值校验失败。 |
| 500 | 未被单独转换的内部错误。 |
| 503 | 亲和拓扑不可用，例如缺少P_IDEV、FE NUMA文件读取失败或宿主拓扑无效。 |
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

> [!NOTE] 说明
> 其中部分状态码为本项目自定义状态码。

## 9. 使用注意事项

- 本文只介绍VM和NPU管理接口。
- 请求中的 `upi` 使用JSON字符串；`count`、`npu_count` 使用整数；`need_nic` 使用布尔值。
- 手动绑定设备后，不要再次通过自动创建接口请求同一设备。
- 请求超时或连接中断后，应先检查资源状态和日志，不要立即重复提交创建或绑定操作。
