# ubdmctl CLI User Guide

## 1. Overview

`ubdmctl` is a command-line tool provided by ub-device-manager that manages virtual machines (VMs) and NPU devices through the local service.

This document describes the following commands:

| Command | Description |
| --- | --- |
| `ubdmctl npu list` | Queries the local NPU device information and binding status. |
| `ubdmctl npu bind` | Allocates the UB Virtual Function Entity (VFE) corresponding to an NPU and binds it to a bus instance. |
| `ubdmctl npu unbind` | Unbinds the associated UB devices under the specified bus instance. |
| `ubdmctl vm create` | Defines and starts a VM based on the base XML and NPU device requirements. |
| `ubdmctl vm delete` | Deletes a VM and unbinds its associated UB devices. |

The following commands are executed as the root user by default. Ensure that the software has been installed and the service has been authorized, and that the ub-device-manager service has been started.

### Kernel Module Check

- Verify that the output contains both `vfio_ub` and `ubmempfd`:

  ```bash
  lsmod | grep -E '^(vfio_ub|ubmempfd)[[:space:]]'
  ```

- If they are not loaded, run the following commands in sequence:

  ```bash
  modprobe vfio-ub
  modprobe ubmempfd
  ```

### Automatic Management or Manual XML Configuration

Typically, use `ubdmctl vm create` to create a VM and `ubdmctl vm delete` to delete a VM; the component automatically handles device binding and unbinding. Run `ubdmctl npu bind` and `ubdmctl npu unbind` only when you need to customize the VM XML configuration.

## 2. Viewing Help

You can view command groups and specific parameters level by level:

```bash
ubdmctl --help
ubdmctl npu --help
ubdmctl vm --help
ubdmctl npu bind --help
ubdmctl vm create --help
```

> [!NOTE]
> Words in command parameter names are connected by underscores, for example, `--npu_ids`, `--xml_path`, and `--need_nic`.

## 3. NPU Management Commands

### 3.1 Querying NPU

#### Function

Queries the device ID, GUID, and bus instance binding information corresponding to the local NPU.

#### Command Format

```bash
ubdmctl npu list
```

#### Return Fields

| Field | Description |
| --- | --- |
| `id` | NPU device ID. |
| `guid` | UB device GUID corresponding to this device. |
| `bus_guid` | GUID of the bound bus instance; an empty value indicates that the device is currently unbound. |

When creating a VM or binding a device, you must use the device ID returned by this command. You must not directly use the device number from npu-smi.

### 3.2 Binding NPU

#### Function

Allocates the UB devices corresponding to NPUs by specified ID or count, creates the corresponding VFE and bus instance through UBS Engine, and binds the VFE to the bus instance.

> [!NOTE]
> This command only allocates and binds devices; it does not create a VM.

#### Command Format

- Allocating by ID:

  ```bash
  ubdmctl npu bind [--upi UPI] --ids IDS
  ```

- Allocating by count:

  ```bash
  ubdmctl npu bind [--upi UPI] --count COUNT
  ```

#### Parameters

| Parameter | Required | Description |
| --- | --- | --- |
| `--upi` | No | Hexadecimal user isolation identifier from `0x0001` to `0x0fff`. Defaults to `0x0001`. |
| `--ids` | Either this or `--count` | Specifies device IDs. Separate multiple IDs with commas; duplicates are not allowed. |
| `--count` | Either this or `--ids` | Number of idle NPUs to select automatically. Supported values are `1`, `2`, `4`, `8`, and `16`. |
| `--need_nic` | No | Whether to allocate the Hi1825 smart NIC VFE paired with the NPU at the same time. The default is `false`. |

> [!NOTE]
>
> - When IDs are specified, the number of devices can only be `1`, `2`, `4`, `8`, or `16`.
> - NPUs correspond one-to-one with their paired Hi1825 smart NICs.
> - `--need_nic` must be passed an explicit boolean value, for example, `--need_nic true`.

#### Examples

- Binding one NPU:

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --ids 1-1
  ```

- Binding two specified NPUs:

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --ids 1-1,1-2
  ```

- Automatically selecting eight idle NPUs:

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --count 8
  ```

- Allocating the paired smart NIC VFE at the same time:

  ```bash
  ubdmctl npu bind \
    --upi 0x000f \
    --ids 1-1 \
    --need_nic true
  ```

#### Return Information

| Field | Description |
| --- | --- |
| `tid` | One of the memory mapping configuration parameters of the ubmempfd driver, used to supplement the VM XML. |
| `uba` | One of the memory mapping configuration parameters of the ubmempfd driver, used to supplement the VM XML. |
| `size` | One of the memory mapping configuration parameters of the ubmempfd driver, used to supplement the VM XML. |
| `bus_guid` | GUID of the bus instance allocated this time, used for XML configuration and subsequent unbinding. |
| `devices` | List of bound devices. Each entry contains the device ID, GUID, and type. |

After devices are bound successfully, save the returned result and use it to supplement the VM XML to complete the creation of the UB passthrough VM.

After the paired smart NIC is allocated, `devices` also contains the corresponding `NIC_VFE`.

### 3.3 Unbinding NPU

#### Function

Queries the associated UB devices bound under a bus instance by its GUID and calls UBS Engine to release the binding.

The unbinding scope is determined by the bus instance, not by a single NPU ID.

#### Command Format

```bash
ubdmctl npu unbind --bus_guid BUS_GUID
```

#### Parameters

| Parameter | Required | Description |
| --- | --- | --- |
| `--bus_guid` | Yes | GUID of the bus instance returned during binding. |

Replace `BUS_GUID` with the actual value returned during binding. After unbinding, check:

```bash
ubdmctl npu list
```

#### Notes

- This command does not automatically stop a VM or undefine it.
- Before unbinding, you must confirm that the related devices are no longer in use by running VMs. While a VM is running, unbinding the NPU VFE it is using fails.
- VMs created with `ubdmctl vm create` are typically deleted and unbound with `ubdmctl vm delete`; you do not need to run this command separately.

## 4. VM Management Commands

### 4.1 Creating a VM

#### Function

Creates a VM based on the base XML and device requirements provided by the user.

- When NPUs are requested, the component allocates and binds the devices, supplements the UB passthrough and host SMBIOS Type 131 configuration, and then calls libvirt to define and start the VM.

- When no NPU is requested, the component uses the base XML to define and start a regular VM.

#### Command Format

> [!NOTE]
>
> We recommend using `--xml_path` with an absolute path on the host, for example `/home/vm-base.xml`. Relative paths are resolved from the service process's working directory.
>
> The file can be in any directory where the `ub-device-manager` service account has execute permission on each parent directory and read permission on the file. **Avoid paths under `/root` because the service account typically cannot access that directory.**
>
> Alternatively, pass the XML content via `--xml_text`. Specify only one of the two options.

```bash
ubdmctl vm create \
  --xml_path XML_PATH \
  [--upi UPI] \
  --npu_ids IDS
```

#### Parameters

| Parameter | Required | Description |
| --- | --- | --- |
| `--xml_path` | Either this or `--xml_text` | Path to the base XML file that the server can read. |
| `--xml_text` | Either this or `--xml_path` | Base XML text. |
| `--upi` | No | Hexadecimal user isolation identifier from `0x0001` to `0x0fff`. Defaults to `0x0001`. |
| `--npu_ids` | No | Specifies NPU device IDs. Separate multiple IDs with commas. |
| `--npu_count` | No | Number of idle NPUs to select automatically. Supported values are `1`, `2`, `4`, `8`, and `16`. |
| `--need_nic` | No | Whether to allocate the paired smart NIC VFE at the same time. The default is `false`. |
| `--cvm` | No | Enable Arm CCA. Defaults to `false`. Use `--cvm true` with a CCA-capable AArch64 environment. |
| `--affinity_policy` | No | Affinity policy between memory and NPUs: `required`, `socket`, or `preferred`. If omitted, the original device selection behavior is retained. |

Parameter requirements:

- You must specify either `--xml_path` or `--xml_text`.
- When requesting NPUs, specify either `--npu_ids` or `--npu_count`.
- When device IDs are specified, duplicates are not allowed, and the number must be 1, 2, 4, 8, or 16.
- When creating a regular VM, omit `--npu_ids` and `--npu_count`; do not pass `--npu_count 0`.
- `--need_nic true` is used together with an NPU request; it is not a separate entry point for allocating NICs.

#### Base XML Requirements

**Required settings for aarch64 NPU passthrough VMs**

In this deployment, the base XML must include both settings whether you supply a file via `--xml_path` or XML text via `--xml_text`. ub-device-manager does not add them automatically.

- Set `<emulator>/usr/bin/qemu-system-aarch64</emulator>` under `<devices>`. This path selects the QEMU build that supports UB passthrough even when the host has multiple QEMU versions.
- Add `<seclabel type="none"></seclabel>` directly under `<domain>`, alongside `<devices>`, to disable libvirt security label confinement for this VM. Without this setting, QEMU may be denied access to `/dev/ubmempfd` and fail to start the VM.

Match the regular VM XML to the host. Use `virt` and `system-serial` on aarch64. On x86_64, use `q35` and `isa-serial` and omit `<gic>`. See section 2.2 of the [regular VM guide](./vm_basics.md) for firmware, image, and QEMU paths.

You must prepare configurations such as CPU, memory, NUMA, disks, firmware, and regular networking.

The input XML must not already contain a UB controller, a UB hostdev, or a `ubmem_vmmu` parameter; the component adds these automatically.

The VM name is specified by `<name>` in the XML; no additional name parameter is needed.

#### Optional Memory Affinity Policy

**Policy Overview**

`--affinity_policy` selects NPUs based on the host NUMA node to which the VM memory is bound.

- It is supported only when used together with `--npu_count`.
- If it is passed together with `--npu_ids`, 400 is returned.
- If this parameter is omitted, the system retains the original NPU selection behavior.

- **NPU affinity NUMA**: A host NUMA node that has an affinity relationship with the NPU.
- **NPU affinity socket**: The host socket to which the NPU affinity NUMA belongs.
- **VM memory binding NUMA set `N`**: All host NUMA node IDs that the VM memory is allowed to use. Duplicate IDs are counted only once.
- **Corresponding socket set `S`**: The socket IDs to which the NUMA nodes in `N` belong. Duplicate IDs are counted only once.

**Policy Selection Rules**

| Policy | Selection Rule |
| --- | --- |
| `required` | Selects only idle NPUs whose **affinity NUMA belongs to set `N`**. Fails if the number of NPUs that meet the condition is insufficient. |
| `socket` | Selects only idle NPUs whose **affinity socket belongs to set `S`**. Fails if the number of NPUs that meet the condition is insufficient. |
| `preferred` | First selects idle NPUs whose **affinity socket belongs to set `S`**. If these are insufficient, it fills the remainder from other idle NPUs whose **affinity socket does not belong to set `S`**. Fails if the total is still insufficient. |

> [!NOTE]
> `preferred` does not give additional priority to NPUs whose affinity NUMA belongs to `N`. None of the three policies guarantees a balanced number of NPUs across NUMA nodes or sockets.

**XML Configuration Requirements**

**All memory uses hugepages, and the host NUMA nodes that are allowed to be used are explicitly specified** (`placement='static'`, `mode='strict'`). Multiple NUMA nodes and cross-socket configurations are supported. Attached memory devices (`devices/memory`) are not currently supported.

Add or modify the following configuration under `<domain>` in the base XML and save it as `/home/vm-affinity.xml`. The following example uses 2 MiB hugepages and host NUMA nodes 1 and 2 (`N={1,2}`). Adjust them based on actual resources:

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

**Multi-NUMA Node Configuration**

If memory binding is configured separately for multiple VM NUMA nodes:

- Individual `memnode` settings take precedence over general `memory` settings.
- In this case, `N` contains the host NUMA node IDs that each part of the memory is allowed to use.
- Note the distinction: the `nodeset` of `numatune` indicates host NUMA node IDs, whereas the `nodeset` of `hugepages/page` indicates NUMA node IDs inside the VM.

**Examples**

Automatically selecting four NPUs with the `preferred` policy:

```bash
ubdmctl vm create \
  --xml_path /home/vm-affinity.xml \
  --upi 0x000f \
  --npu_count 4 \
  --affinity_policy preferred
```

When `--need_nic true` is also specified, NPUs are selected only from those with idle paired NIC_VFEs. For error codes, see [common error codes in this document](#7-common-error-codes).

#### Examples

- Creating a VM with specified NPUs:

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_ids 1-1
  ```

- Creating a VM with two specified NPUs:

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_ids 1-1,1-2
  ```

- Automatically selecting eight idle NPUs:

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_count 8
  ```

- Allocating the paired smart NIC VFE at the same time:

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f \
    --npu_count 8 \
    --need_nic true
  ```

- Creating a regular VM without NPUs:

  ```bash
  ubdmctl vm create \
    --xml_path /home/vm-base.xml \
    --upi 0x000f
  ```

- Checking after creation:

  ```bash
  virsh list --all
  ubdmctl npu list
  ```

### 4.2 Deleting a VM

#### Function

Deletes a VM by name.

For NPU passthrough VMs, the component stops the running VM, undefines it, and unbinds the associated UB devices under its bus instance.

#### Command Format

```bash
ubdmctl vm delete VM_NAME
```

The VM name is a positional argument; `--name` is not used.

#### Examples

Deleting the VM named `vm-base`:

```bash
ubdmctl vm delete vm-base
```

Checking the result:

```bash
virsh list --all
ubdmctl npu list
```

#### Notes

- Deleting a running VM forcibly stops the VM. It is recommended that you save service data before running `ubdmctl vm delete`.
- Using only `virsh` to undefine a VM does not call UBS Engine to release the device binding.

## 5. Debug Output

Service commands support `--verbose` or `-v` to display request parameters and more detailed error information.

Examples are as follows:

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

> [!NOTE]
> `--verbose` is an option of a specific service command and must be placed after the subcommand.

Command execution results:

- On success, a success message is displayed.
- On failure, an error message is displayed and a non-zero exit code is returned.

## 6. Two Ways to Operate VMs

### 6.1 Automatic Creation and Deletion

Use `ubdmctl npu list` to view devices, `ubdmctl vm create` to create a VM, and `ubdmctl vm delete` to delete a VM and unbind devices. For parameters and examples, see [VM management commands](#4-vm-management-commands).

### 6.2 Manual Binding and Creation

This applies to scenarios where you need to configure the UB XML yourself. The procedure is as follows:

1. Use `ubdmctl npu bind` to allocate and bind devices.
2. Save the returned bus instance GUID, device GUID, and mapping parameters.
3. Manually supplement the base XML configuration based on the returned information.
4. Use `virsh define` and `virsh start` to define and start the VM.
5. When the VM is no longer needed, stop the VM and undefine it first, and then run `ubdmctl npu unbind` to unbind the devices.

> [!NOTE]
>
> - Do not request creation again through `ubdmctl vm create` for devices that have been manually bound.
> - Do not submit XML to which UB configuration has already been added to the automatic creation API.

For the correspondence between binding output fields and XML, the configuration of UB passthrough devices and SMBIOS Type 131, and the manual creation steps, see the [NPU Passthrough VM XML Configuration Guide](./npu_passthrough_xml.md). For the workflow in which the component automatically creates the VM, see the [Quick Start](./quick_start.md).

## 7. Common Error Codes

When a command fails, the error code and error message returned by the server are displayed, and the command ends with a non-zero exit code.

| Error Code | Description |
| --- | --- |
| 400 | Service parameters, XML structure, or memory binding format do not meet requirements, for example, an affinity policy passed together with `npu_ids`, a missing `npu_count`, missing hugepages or memory binding, an unsupported binding mode, or an incorrect `nodeset` format. |
| 422 | Request parameter type, format, or enumeration value validation failed. |
| 500 | Internal errors that are not mapped to a specific status code. |
| 503 | NPU affinity topology information is unavailable. |
| 531 | VM deletion failed. |
| 532 | libvirt connection failed. |
| 533 | VM information query failed. |
| 534 | Device unbinding failed. |
| 543 | Errors related to XML construction or failure to obtain Type 131. |
| 544 | VM definition or startup failed. |
| 545 | Device selection failed, including insufficient idle NPUs that meet the affinity policy, specified devices that do not exist or are already bound, and XML memory binding referencing a NUMA node that does not exist on the host (the XML must be corrected). This also applies when no paired NIC VFE is available or the NPU cannot be mapped to a unique NIC PFE and VFE. |
| 546 | Before binding devices, the server could not determine whether an H2N link check was required. |
| 547 | During VM creation, the H2N link check failed before NIC VFE configuration. For example, the links did not remain healthy for the required duration before the timeout. Standalone NPU binding skips this check. |
| 548 | No unbindable devices were found under the specified bus instance. |
| 549 | NIC VFE configuration failed, for example, when setting the MAC address or S-VLAN ID. |
