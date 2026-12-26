# ub-device-manager HTTP API User Guide

## 1. Introduction

ub-device-manager provides an HTTP API through a local Unix domain socket for virtual machine (VM) and NPU device management.

The default socket path is:

```text
/var/run/ub_device_manager/ub_device_manager.sock
```

The current API does not listen on a TCP port. The `http://localhost` in the examples is only a logical address in an HTTP request; the actual connection is established through the Unix domain socket.

This document describes the following service APIs:

| Method | Path | Description |
| --- | --- | --- |
| GET | `/npu` | Query information about local NPU devices. |
| POST | `/npu/bind` | Allocate and bind the UB device corresponding to an NPU. |
| POST | `/npu/unbind` | Unbind the devices associated with a specified bus instance. |
| POST | `/vm/create` | Define and start a VM. |
| DELETE | `/vm/{name}` | Delete a VM and unbind the associated UB devices. |

## 2. Prerequisites

- ub-device-manager is started.
- The calling user has socket access permissions.
- UBS Engine, libvirt, and the related driver environments are deployed.

This document uses curl to demonstrate API calls. curl must support `--unix-socket`.

The examples use `--noproxy '*'` so that local UDS requests do not go through a network proxy.

Operations such as creation, binding, and deletion wait for the execution result from the server and do not return a background task ID.

## 3. Querying NPU

### API

```text
GET /npu
```

There are no request parameters.

### Example Request

```bash
curl --noproxy '*' \
  --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
  http://localhost/npu
```

### Successful Response

The HTTP status code is `200` and the response body is an array. The following is only a format example:

```json
[
  {
    "id": "1-1",
    "guid": "cc08-a002-0-2-000000-000000e70e940189",
    "bus_guid": ""
  }
]
```

| Field | Type | Description |
| --- | --- | --- |
| `id` | string | NPU device ID. |
| `guid` | string | UB device GUID corresponding to the device. |
| `bus_guid` | string or null | GUID of the bound bus instance. It may be an empty string or null when the device is unbound. |

When requesting a device, use `id` instead of directly using the device number reported by npu-smi.

## 4. Binding NPU

### API

```text
POST /npu/bind
```

### Request Parameters

| Parameter | JSON Type | Required | Description |
| --- | --- | --- | --- |
| `upi` | string | No | Hexadecimal user isolation identifier from `0x0001` to `0x0fff`. Defaults to `0x0001`. |
| `ids` | array[string] | Choose one with `count` | List of device IDs. Duplicate IDs are not allowed. |
| `count` | integer | Choose one with `ids` | Number of idle NPUs to select automatically. Supported values: 1, 2, 4, 8, and 16. |
| `need_nic` | boolean | No | Whether to also allocate the paired Hi1825 NIC Virtual Function Entity (VFE). The default is false. |

When IDs are specified, the quantity must also be 1, 2, 4, 8, or 16.

### Example Request

1. Allocate two specified NPUs and the paired smart NIC VFE:

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "upi": "0x000f",
        "ids": ["1-1", "1-2"],
        "need_nic": true
      }' \
      http://localhost/npu/bind
    ```

2. Automatically select by quantity:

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

### Successful Response

The HTTP status code is `200` and the response body is an object:

| Field | Type | Description |
| --- | --- | --- |
| `tid` | integer | Device mapping parameter for VM XML. |
| `uba` | integer | Device mapping parameter for VM XML. |
| `size` | integer | Mapping size parameter for VM XML. |
| `bus_guid` | string | GUID of the bus instance allocated this time. |
| `devices` | array[object] | List of bound devices. |

Each object in `devices` contains:

| Field | Type | Description |
| --- | --- | --- |
| `id` | string | Device ID. |
| `guid` | string | UB GUID corresponding to the device. |
| `type` | string | Device type, for example, `NPU` or `NIC_VFE`. |

This API creates, allocates, and binds the associated VFEs through UBS Engine, but does not create a VM. The caller must save the returned information for manual XML configuration and later unbinding.

## 5. Unbinding NPU

### API

```text
POST /npu/unbind
```

### Request Parameters

| Parameter | Type | Required | Description |
| --- | --- | --- | --- |
| `bus_guid` | string | Yes | Bus instance GUID returned at binding. It cannot be empty. |

### Example Request

Replace `BUS_GUID` with the actual value:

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

### Successful Response

```json
{
  "msg": "Unbind NPU devices successfully"
}
```

> [!NOTE]
> This API unbinds the associated devices by bus instance. It does not automatically stop or undefine a VM. Before calling it, confirm that the devices are no longer in use by any running VM.

## 6. Creating a VM

**Required settings for aarch64 NPU passthrough VMs**

In this deployment, the base XML must include both settings whether you supply a file via `xml_path` or XML text via `xml_text`. ub-device-manager does not add them automatically.

- Set `<emulator>/usr/bin/qemu-system-aarch64</emulator>` under `<devices>`. This path selects the QEMU build that supports UB passthrough even when the host has multiple QEMU versions.
- Add `<seclabel type="none"></seclabel>` directly under `<domain>`, alongside `<devices>`, to disable libvirt security label confinement for this VM. Without this setting, QEMU may be denied access to `/dev/ubmempfd` and fail to start the VM.

Match the regular VM XML to the host. Use `virt` and `system-serial` on aarch64. On x86_64, use `q35` and `isa-serial` and omit `<gic>`. See section 2.2 of the [regular VM guide](./vm_basics.md) for firmware, image, and QEMU paths.

### API

```text
POST /vm/create
```

### Request Parameters

> [!NOTE]
>
> We recommend using `xml_path` with an absolute path on the host, for example `/home/vm-base.xml`. Relative paths are resolved from the service process's working directory.
>
> The file can be in any directory where the `ub-device-manager` service account has execute permission on each parent directory and read permission on the file. **Avoid paths under `/root` because the service account typically cannot access that directory.**
>
> Alternatively, pass the XML content via `xml_text`. Specify only one of the two options.

Parameter descriptions:

| Parameter | JSON Type | Required | Description |
| --- | --- | --- | --- |
| `xml_path` | string | Choose one with `xml_text` | Path to a base XML file that the server can read. |
| `xml_text` | string | Choose one with `xml_path` | Base XML text. |
| `upi` | string | No | Hexadecimal user isolation identifier from `0x0001` to `0x0fff`. Defaults to `0x0001`. |
| `npu_ids` | array[string] | No | List of specified device IDs. |
| `npu_count` | integer | No | Number of NPUs to select automatically. Supported values: 1, 2, 4, 8, and 16. |
| `need_nic` | boolean | No | Whether to also allocate the paired smart NIC VFE. The default is false. |
| `affinity_policy` | string or null | No | Memory-to-NPU affinity policy: `required`, `socket`, or `preferred`. When omitted or set to null, the original device selection behavior is retained. |

Parameter requirements:

- Either XML text or an XML path must be provided.
- When requesting NPUs, exactly one of `npu_ids` and `npu_count` must be specified.
- When IDs are specified, duplicates are not allowed and the quantity must be 1, 2, 4, 8, or 16.
- When creating a regular VM, omit `npu_ids` and `npu_count`; do not pass 0.
- The base XML must not already contain a UB controller, a UB hostdev, or a `ubmem_vmmu` parameter.
- `affinity_policy` is supported only in combination with `npu_count`. It requires all memory to use hugepages and explicitly uses `static` and `strict` host memory binding. Multiple NUMA nodes and cross-socket configurations are supported.
- When an affinity policy is used, the server returns 400 directly if `npu_ids` is not `null` (including an empty list) or if `npu_count` is not specified.

### Optional Memory Affinity Policy

**Core Concept Definitions**

The following describes the terms used in the policies:

- **NPU affinity NUMA**: A host NUMA node that has an affinity relationship with the NPU.
- **NPU affinity socket**: The host socket to which the NPU affinity NUMA belongs.
- **VM memory binding NUMA set `N`**: All host NUMA node IDs that VM memory is allowed to use, determined by the memory binding configuration in the XML. Duplicate IDs are counted only once.
- **Socket set `S` corresponding to the VM memory binding NUMA set**: Each NUMA node in `N` belongs to a socket. Collect the socket IDs, counting duplicate IDs only once, to obtain `S`.

Example:

If the XML configuration allows VM memory to use host NUMA nodes 1 and 2, then `N={1,2}`. If NUMA node 1 belongs to socket 0 and NUMA node 2 belongs to socket 1, then `S={0,1}`.

A policy determines whether the affinity NUMA or affinity socket of each candidate NPU belongs to the preceding sets.

**Policy Selection Rules**

| Policy | Selection Rule |
| --- | --- |
| `required` | Selects only idle NPUs whose **affinity NUMA belongs to the VM memory binding NUMA set `N`**. The operation fails when the number of NPUs that meet the condition is less than `npu_count`. |
| `socket` | Selects only idle NPUs whose **affinity socket belongs to the socket set `S` corresponding to the VM memory binding NUMA set**. The operation fails when the number of NPUs that meet the condition is less than `npu_count`. |
| `preferred` |<ol><li> Preferentially selects idle NPUs whose **affinity socket belongs to set `S`**.</li><li> When the quantity is insufficient, fills the remainder from other idle NPUs whose **affinity socket does not belong to set `S`**.</li><li> The operation fails when all idle NPUs are still fewer than `npu_count`.</li></ol> |

The sets are used to determine whether each NPU meets the condition. They do not require an NPU to be allocated from every NUMA node or socket in the set.

> [!NOTE]
>
> - For `preferred`, among candidates whose affinity socket belongs to set `S`, no additional priority is given based on whether the NPU affinity NUMA belongs to set `N`.
> - During automatic NPU selection, NPUs within each priority level are selected in ascending order of their UBS Engine device ID strings.
> - When `npu_ids` is specified, `affinity_policy` must be omitted and the specified devices are used following the original flow.
> - When `affinity_policy` is omitted or set to `null`, the newly added memory affinity XML checks and topology reads are not performed, and automatic NPU selection still follows inventory order.

**Prerequisites and Constraints**

- All VM memory must use hugepages, configured through `memoryBacking/hugepages`.
- Specify the host NUMA nodes that VM memory is allowed to use through `numatune`, using `placement='static'` and `mode='strict'`. One or more host NUMA nodes are allowed, and cross-socket configurations are also supported.
- When an affinity policy is enabled, the XML must not contain `<memory>` additional memory devices (such as DIMM or virtio-mem) under `<devices>`.

Example:

Add or modify the following two configuration sections at the same level as `<cpu>` in the base XML, and save the file as `/home/vm-affinity.xml`. This is a configuration fragment. You need to retain the other content of the base XML and adjust the hugepage size and NUMA node IDs based on the host resources:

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

**Rules for Determining Set N**

The preceding example allows VM memory to use host NUMA nodes 1 and 2, so `N={1,2}`. Host NUMA nodes can be bound in this way even when no NUMA division is configured inside the VM.

A VM can also be divided into multiple NUMA nodes internally, each associated with a portion of the VM memory. The NUMA node IDs inside the VM and the host NUMA node IDs must be considered separately.

When memory binding is configured separately for these nodes, `N` is determined by the following rules:

1. For each NUMA node inside the VM, if a corresponding `numatune/memnode` configuration exists, use the host NUMA node IDs in that configuration.
2. When no separate `memnode` configuration exists, use the host NUMA node IDs in `numatune/memory`.
3. Combine the host NUMA node IDs allowed for each portion of memory, counting duplicate IDs only once, to obtain `N`.

Example:

One portion of memory is allowed to use host NUMA nodes `0,1` and another portion is allowed to use `1,2`. After merging and removing duplicates, `N={0,1,2}`.
> [!NOTE]
>
> The `nodeset` of `hugepages/page` is filled with the NUMA node IDs inside the VM.
> The `nodeset` of `numatune` is filled with the host NUMA node IDs.
> The component selects NPUs based on set `N`. It does not guarantee a balanced memory allocation ratio or NPU count across NUMA nodes.

When `need_nic=true` is also passed, automatic NPU selection first excludes NPUs without an idle paired NIC_VFE, and then performs affinity filtering.

**Error Codes**

- 400: Returned when an affinity policy and `npu_ids` are passed together, `npu_count` is missing, or the hugepage, memory binding format, or mode in the XML does not meet the requirements.
- 422: Returned when a parameter type or policy enumeration value is invalid.
- 503: Returned when the affinity topology fails to be read.
- 545: Currently returned when there are insufficient idle NPUs that meet the policy, or when the XML memory binding references a NUMA node that does not exist on the host. In this case, check and modify the host NUMA node IDs in the XML. For the complete list of status codes, see [Common Status Codes in This Document](#82-common-status-codes).

### Example Request

1. Create a VM using a specified NPU:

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

2. Automatically select eight NPUs and allocate the paired smart NIC:

    ```bash
    curl --noproxy '*' \
      --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
      -X POST \
      -H 'Content-Type: application/json' \
      -d '{
        "xml_path": "/home/vm-base.xml",
        "upi": "0x000f",
        "npu_count": 8,
        "need_nic": true
      }' \
      http://localhost/vm/create
    ```

3. Create a regular VM:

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

4. Using `/home/vm-affinity.xml` prepared in this section, automatically select four NPUs based on the `preferred` policy:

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

5. When using `xml_text`, pass the complete XML as a JSON string and properly escape the double quotation marks and line breaks in it.

### Successful Response

```json
{
  "msg": "Create VM successfully"
}
```

The API completes device allocation, binding, XML supplementation, and libvirt definition and startup. The VM name is specified by `<name>` in the base XML.

## 7. Deleting a VM

### API

```text
DELETE /vm/{name}
```

### Path Parameters

| Parameter | Type | Description |
| --- | --- | --- |
| `name` | string | VM name. |

### Example Request

```bash
curl --noproxy '*' \
  --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
  -X DELETE \
  http://localhost/vm/vm-base
```

### Successful Response

```json
{
  "msg": "Deleted vm-base successfully."
}
```

Deleting a running VM forcibly stops the VM. The API undefines it and unbinds the associated UB devices, but does not delete the disk files.

## 8. Response and Error Handling

### 8.1 Viewing Status Codes and Response Headers

Add `-i` to curl to view the HTTP status code, response headers, and response body at the same time:

```bash
curl --noproxy '*' \
  --unix-socket /var/run/ub_device_manager/ub_device_manager.sock \
  -i \
  http://localhost/npu
```

A request usually contains the following response headers:

| Response Header | Description |
| --- | --- |
| `X-Request-ID` | Request ID, which can be used to correlate server logs. |
| `X-Process-Time` | Server processing time, in seconds. |

> [!NOTE]
> By default, curl does not return a failure exit code solely because of an HTTP 4xx/5xx status.

### 8.2 Common Status Codes

| Status Code | Description |
| --- | --- |
| 200 | Operation succeeded. |
| 400 | Service parameters, XML structure, or memory binding format do not meet the requirements, for example, an affinity policy and `npu_ids` are passed together, `npu_count` is missing, hugepages or memory binding is missing, the binding mode is unsupported, or the `nodeset` format is incorrect. |
| 422 | Request parameter type, format, or enumeration value fails validation. |
| 500 | An internal error that is not mapped to a specific status code. |
| 503 | Affinity topology is unavailable, for example, P_IDEV is missing, reading the FE NUMA file fails, or the host topology is invalid. |
| 531 | VM deletion failed. |
| 532 | libvirt connection failed. |
| 533 | VM information query failed. |
| 534 | Device unbinding failed. |
| 543 | An XML construction error occurred or Type 131 retrieval failed. |
| 544 | VM definition or startup failed. |
| 545 | Device selection failed, including insufficient idle NPUs that meet the affinity policy, a specified device that does not exist or is already bound, or XML memory binding that references a NUMA node that does not exist on the host (the XML must be corrected). This also applies when no paired NIC VFE is available or the NPU cannot be mapped to a unique NIC PFE and VFE. |
| 546 | Before binding devices, the server could not determine whether an H2N link check was required. |
| 547 | During VM creation, the H2N link check failed before NIC VFE configuration. For example, the links did not remain healthy for the required duration before the timeout. Standalone NPU binding skips this check. |
| 548 | No unbindable device is found under the specified bus instance. |
| 549 | NIC VFE configuration failed, for example, when setting the MAC address or S-VLAN ID. |

> [!NOTE]
> Some of these status codes are custom status codes defined by this project.

## 9. Usage Notes

- This document describes only VM and NPU management APIs.
- In requests, `upi` uses a JSON string; `count` and `npu_count` use integers; `need_nic` uses a boolean value.
- After devices are bound manually, do not request the same devices again through the automatic creation API.
- After a request times out or the connection is interrupted, check the resource status and logs first. Do not immediately resubmit a creation or binding operation.
