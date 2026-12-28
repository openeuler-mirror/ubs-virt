# ub-device-manager Python SDK User Guide

## 1. Overview

ub-device-manager provides a Python SDK for creating virtual machines (VMs) and managing NPU devices.

SDK package path:

```output
ub_device_manager.ub_dm_sdk
```

This document describes the following APIs:

| API | Description |
| --- | --- |
| `get_host_npu_device()` | Queries the local NPU device information and binding status. |
| `bind_npu_device()` | Allocates the UB Virtual Function Entity (VFE) corresponding to the NPU and binds it to a bus instance. |
| `unbind_npu_device()` | Unbinds the associated UB devices under the specified bus instance. |
| `create_vm()` | Defines and starts a VM based on the base XML and device requirements. |
| `delete_vm()` | Deletes a VM and unbinds its associated UB devices. |

The SDK uses synchronous calls. A function call waits for the server to return a result and does not return a background task ID.

Regular users can use `create_vm()` and `delete_vm()` directly to create and delete VMs without binding devices separately in advance.

`bind_npu_device()` and `unbind_npu_device()` are intended for developers who need to configure the UB XML themselves or integrate a custom device management workflow.

## 2. Prerequisites

- ub-device-manager has been deployed and started.
- The calling program uses Python 3.11 and can import the SDK.
- The calling user has access permissions to the SDK files and the service socket.

To check whether the SDK can be imported:

```bash
python3.11 -c "import ub_device_manager.ub_dm_sdk; print('SDK available')"
```

## 3. Creating a Client

```python
from ub_device_manager.ub_dm_sdk import UbDeviceManagerClient

client = UbDeviceManagerClient(
    uds_path="/var/run/ub_device_manager/ub_device_manager.sock",
    timeout=1200.0,
)
```

| Parameter | Default Value | Description |
| --- | --- | --- |
| `uds_path` | Default socket path | Path to the server Unix domain socket. |
| `timeout` | `10.0` | HTTP request timeout, in seconds. You can increase it appropriately for time-consuming operations such as creation and deletion. |

When `uds_path` is not explicitly specified, the SDK first uses the environment variable `UBDM_UDS_PATH`; otherwise, it uses the default path.

The following examples all reuse the `client` defined above.

## 4. NPU Management APIs

### 4.1 Querying NPU

#### API

```python
get_host_npu_device(client=None)
```

#### Example

```python
from ub_device_manager.ub_dm_sdk import get_host_npu_device

devices = get_host_npu_device(client=client)

for device in devices:
    print(device.id, device.guid, device.bus_guid)
```

Returns a list of `NpuDeviceInfo` objects:

| Field | Description |
| --- | --- |
| `id` | NPU device ID. |
| `guid` | Corresponding UB device GUID. |
| `bus_guid` | GUID of the bound bus instance; it may be `None` or an empty string when unbound. |

> [!NOTE]
> When creating or binding, use the device ID returned by this API. Do not directly use the device number from npu-smi.

### 4.2 Binding NPU

#### API

```python
bind_npu_device(
    upi="0x0001",
    ids=None,
    count=None,
    need_nic=False,
    client=None,
)
```

#### Parameters

| Parameter | Required | Description |
| --- | --- | --- |
| `upi` | No | Hexadecimal user isolation identifier from `0x0001` to `0x0fff`. Defaults to `0x0001`. |
| `ids` | Either this or `count` | List of device ID strings. Duplicates are not allowed. |
| `count` | Either this or `ids` | Number of idle NPUs to select automatically. Supported values are 1, 2, 4, 8, and 16. |
| `need_nic` | No | Whether to allocate the paired Hi1825 NIC VFE at the same time. The default is `False`. |
| `client` | No | Client object. If omitted, the default client is used. |

> [!NOTE]
> When IDs are specified, the number of devices is also limited to 1, 2, 4, 8, or 16.

#### Examples

Allocating two specified NPUs and their paired Hi1825 NIC VFEs:

```python
from ub_device_manager.ub_dm_sdk import bind_npu_device

tid, uba, size, bus_guid, devices = bind_npu_device(
    upi="0x000f",
    ids=["1-1", "1-2"],
    need_nic=True,
    client=client,
)

print("tid:", tid)
print("uba:", uba)
print("size:", size)
print("bus_guid:", bus_guid)

for device in devices:
    print(device.id, device.guid, device.type)
```

Automatic selection by count:

```python
tid, uba, size, bus_guid, devices = bind_npu_device(
    upi="0x000f",
    count=8,
    client=client,
)
```

#### Return Values

A tuple is returned in the following order:

```text
(tid, uba, size, bus_guid, devices)
```

| Return Value | Description |
| --- | --- |
| `tid`, `uba`, `size` | Device mapping parameters used to supplement the VM XML. |
| `bus_guid` | GUID of the bus instance allocated this time. |
| `devices` | List of `BoundUbDevice` objects. Each entry contains `id`, `guid`, and `type`. |

> [!NOTE]
> This API does not create a VM. After a successful call, you must save the returned information for manual XML configuration and subsequent unbinding.

### 4.3 Unbinding NPU

#### API

```python
unbind_npu_device(bus_guid, client=None)
```

#### Example

```python
from ub_device_manager.ub_dm_sdk import unbind_npu_device

unbind_npu_device(
    bus_guid="BUS_GUID",
    client=client,
)
```

Replace `BUS_GUID` with the actual value returned during binding.

This function returns `None` on success.

The unbinding scope is determined by the bus instance, not by a single NPU ID. Before unbinding, you must confirm that the related devices are no longer in use by running VMs.

## 5. VM Management APIs

### 5.1 Creating a VM

**Required settings for aarch64 NPU passthrough VMs**

In this deployment, the base XML must include both settings whether you supply a file via `xml_path` or XML text via `xml_text`. ub-device-manager does not add them automatically.

- Set `<emulator>/usr/bin/qemu-system-aarch64</emulator>` under `<devices>`. This path selects the QEMU build that supports UB passthrough even when the host has multiple QEMU versions.
- Add `<seclabel type="none"></seclabel>` directly under `<domain>`, alongside `<devices>`, to disable libvirt security label confinement for this VM. Without this setting, QEMU may be denied access to `/dev/ubmempfd` and fail to start the VM.

Match the regular VM XML to the host. Use `virt` and `system-serial` on aarch64. On x86_64, use `q35` and `isa-serial` and omit `<gic>`. See section 2.2 of the [regular VM guide](./vm_basics.md) for firmware, image, and QEMU paths.

#### API

> [!NOTE]
>
> We recommend using `xml_path` with an absolute path on the host, for example `/home/vm-base.xml`. Relative paths are resolved from the service process's working directory.
>
> The file can be in any directory where the `ub-device-manager` service account has execute permission on each parent directory and read permission on the file. **Avoid paths under `/root` because the service account typically cannot access that directory.**
>
> Alternatively, pass the XML content via `xml_text`. Specify only one of the two options.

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
)
```

#### Parameters

Parameter descriptions:

| Parameter | Required | Description |
| --- | --- | --- |
| `upi` | No | Hexadecimal user isolation identifier from `0x0001` to `0x0fff`. Defaults to `0x0001`. |
| `xml_text` | Either this or `xml_path` | Base XML text. |
| `xml_path` | Either this or `xml_text` | Path to the base XML file that the server can read. |
| `need_nic` | No | Whether to allocate the paired Hi1825 NIC VFE at the same time. |
| `npu_ids` | No | List of NPU device ID strings. |
| `npu_count` | No | Number of NPUs to select automatically. Supported values are 1, 2, 4, 8, and 16. |
| `client` | No | Client object. |
| `affinity_policy` | No | Affinity policy between memory and NPUs: `"required"`, `"socket"`, or `"preferred"`. The default is `None`, which retains the original device selection behavior. |

Parameter requirements:

- You must specify either `xml_text` or `xml_path`.
- When requesting NPUs, specify either `npu_ids` or `npu_count`.
- When device IDs are specified, duplicates are not allowed, and the number must be 1, 2, 4, 8, or 16.
- When creating a regular VM, omit `npu_ids` and `npu_count`.
- `affinity_policy` is supported only when used together with `npu_count`. If it is passed together with `npu_ids` (including an empty list), or if `npu_count` is not specified, the server returns 400.
- The input base XML must not already contain a UB controller, a UB hostdev, or a `ubmem_vmmu` parameter.

#### Optional Memory Affinity Policy

**Core Concept Definitions**

First, the following terms are used in the policies:

- **NPU affinity NUMA**: A host NUMA node that has an affinity relationship with the NPU.
- **NPU affinity socket**: The host socket to which the NPU affinity NUMA belongs.
- **VM memory binding NUMA set `N`**: All host NUMA node IDs that the VM memory is allowed to use, determined by the memory binding configuration in the XML. Duplicate IDs are counted only once.
- **Socket set `S` corresponding to the VM memory binding NUMA set**: Each NUMA node in `N` has a socket to which it belongs. Collecting these socket IDs together, counting duplicate IDs only once, gives `S`.

Example:

If the XML configuration allows VM memory to use host NUMA nodes 1 and 2, then `N={1,2}`. If NUMA 1 belongs to socket 0 and NUMA 2 belongs to socket 1, then `S={0,1}`.

The policies determine whether the affinity NUMA or affinity socket of each candidate NPU belongs to the sets above.

**Policy Selection Rules**

| Policy | Selection Rule |
| --- | --- |
| `required` | Selects only idle NPUs whose **affinity NUMA belongs to the VM memory binding NUMA set `N`**. Fails if the number of NPUs that meet the condition is less than `npu_count`. |
| `socket` | Selects only idle NPUs whose **affinity socket belongs to the socket set `S` corresponding to the VM memory binding NUMA set**. Fails if the number of NPUs that meet the condition is less than `npu_count`. |
| `preferred` | First selects idle NPUs whose **affinity socket belongs to set `S`**. If these are insufficient, it fills the remainder from other idle NPUs whose **affinity socket does not belong to set `S`**. Fails if the number of all idle NPUs is still less than `npu_count`. |

The sets are used to determine whether each NPU meets the conditions; they do not require an NPU to be allocated from every NUMA node or socket in the sets.

> [!NOTE]
>
> - For `preferred`, among candidates whose affinity socket belongs to set `S`, no additional priority is given based on whether the NPU's affinity NUMA belongs to set `N`.
> When automatically selecting NPUs, within each priority level, NPUs are selected in ascending order of their UBS Engine device ID strings.
> When `npu_ids` is specified, `affinity_policy` must be omitted, and the specified devices are used following the original workflow.
> When `affinity_policy` is omitted or `None` is passed, the new memory affinity XML checks and topology reading are not performed, and automatic NPU selection still proceeds in inventory order.

**Prerequisites and Constraints**

- All memory of the VM must use hugepages, configured through `memoryBacking/hugepages`.
- Specify the host NUMA nodes that the VM memory is allowed to use through `numatune`, using the `placement='static'` and `mode='strict'` configuration. One or more host NUMA nodes are allowed, and cross-socket configurations are also supported.
- When an affinity policy is enabled, the XML must not contain `<memory>` additional memory devices under `<devices>` (such as DIMM or virtio-mem).

Example:

Add or modify the following two configuration sections at the same level as `<cpu>` in the base XML, and save the file as `/home/vm-affinity.xml`. These are configuration snippets; you must retain the other content of the base XML and adjust the hugepage size and NUMA node IDs based on the host resources:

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

The preceding example allows VM memory to use host NUMA nodes 1 and 2, so `N={1,2}`. Host NUMA nodes can be bound in this way even if no NUMA division is configured inside the VM.

A VM can also be divided internally into multiple NUMA nodes, each associated with a portion of the VM memory. The NUMA node IDs inside the VM and the host NUMA node IDs must be considered separately.

When memory binding is configured separately for these nodes, `N` is determined as follows:

1. For each NUMA node inside the VM, if a corresponding `numatune/memnode` configuration exists, use the host NUMA node IDs in that configuration.
2. If no separate `memnode` configuration exists, use the host NUMA node IDs in `numatune/memory`.
3. Combine the host NUMA node IDs that each part of the memory is allowed to use, counting duplicate IDs only once, to obtain `N`.

Example:

If one part of the memory is allowed to use host NUMA nodes `0,1` and another part is allowed to use `1,2`, then `N={0,1,2}`.

> [!NOTE]
>
> The `nodeset` of `hugepages/page` contains the NUMA node IDs inside the VM.
> The `nodeset` of `numatune` contains the host NUMA node IDs.
> The component selects NPUs based on set `N`; it does not guarantee a balanced memory allocation ratio or NPU count across NUMA nodes.

When `need_nic=True` is also passed, automatic NPU selection first excludes NPUs without idle paired NIC_VFEs and then performs affinity filtering.

**Error Codes**

- 400: Returned when an affinity policy is passed together with `npu_ids`, `npu_count` is missing, or the hugepage or memory binding format or mode in the XML does not meet requirements.
- 422: Returned when a parameter type or policy enumeration value is invalid.
- 503: Returned when affinity topology reading fails.
- 545: Currently returned when there are insufficient idle NPUs that meet the policy, or when the XML memory binding references a NUMA node that does not exist on the host. In this case, you must check and correct the host NUMA node IDs in the XML.

#### Examples

1. Creating a VM with specified NPUs:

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

2. Automatically selecting eight NPUs and allocating paired Hi1825 NICs:

    ```python
    result = create_vm(
        upi="0x000f",
        xml_path="/home/vm-base.xml",
        npu_count=8,
        need_nic=True,
        client=client,
    )
    ```

3. Using XML text:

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

4. Creating a regular VM:

    ```python
    result = create_vm(
        upi="0x000f",
        xml_path="/home/vm-base.xml",
        client=client,
    )
    ```

5. Using the `/home/vm-affinity.xml` prepared in this section, automatically select four NPUs with the `preferred` policy. The `client` is the one configured with a longer timeout earlier:

    ```python
    result = create_vm(
        upi="0x000f",
        xml_path="/home/vm-affinity.xml",
        npu_count=4,
        affinity_policy="preferred",
        client=client,
    )
    ```

6. On success, a dictionary is returned:

    ```python
    {"msg": "Create VM successfully"}
    ```

### 5.2 Deleting a VM

#### API

```python
delete_vm(vm_name, client=None)
```

#### Example

```python
from ub_device_manager.ub_dm_sdk import delete_vm

result = delete_vm(
    vm_name="vm-base",
    client=client,
)

print(result)
```

The current implementation returns the response parsed by the server:

```python
{"msg": "Deleted vm-base successfully."}
```

Deleting a running VM forcibly stops the VM. Deletion undefines the VM and unbinds the associated UB devices, but does not delete the disk files.

## 6. Usage Notes

- `ids` and `npu_ids` use Python lists of strings, not a single string joined by commas.
- `need_nic` uses the Python boolean values `True` or `False`.
- After manually binding devices, use the returned information to configure the XML and create the VM through libvirt. Do not request the automatic creation API to allocate the same devices again.

When you request a paired NIC (`need_nic=True`), the SDK raises `httpx.HTTPStatusError` if the server returns one of the following status codes. Read `response.status_code` on the exception to identify the error.

| Status Code | Description |
| --- | --- |
| 545 | Device selection failed. For example, no paired NIC VFE is available or the NPU cannot be mapped to a unique NIC PFE and VFE. |
| 546 | Before binding devices, the server could not determine whether an H2N link check was required. |
| 547 | During VM creation, the H2N link check failed before NIC VFE configuration. For example, the links did not remain healthy for the required duration before the timeout. Standalone NPU binding skips this check. |
| 549 | NIC VFE configuration failed, for example, when setting the MAC address or S-VLAN ID. |
