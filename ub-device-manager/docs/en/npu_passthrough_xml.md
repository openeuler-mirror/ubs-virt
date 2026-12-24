# NPU Passthrough VM XML Configuration Guide

This document describes the XML configuration method for NPU passthrough virtual machines (VMs), including configuring UB passthrough devices based on device binding results and passing host SMBIOS Type 131 information to the VM.

This document is intended for developers who need to configure XML manually. It follows the sequence of "prepare the base XML → bind devices → configure UB passthrough and Type 131 → define and start the VM" and provides verification and cleanup steps.

Users who use `ubdmctl vm create` to automatically create VMs can directly refer to [Quick Start](./quick_start.md). The component automatically completes device binding and the related XML configuration, so the manual procedure in this document is not needed.

## 1. Preparing the Base XML

> **Required for regular VMs.** Add `<seclabel type="none"></seclabel>` as a direct child of `<domain>` in the base XML. Without this setting, QEMU may be denied access to the `ubmempfd` device node `/dev/ubmempfd`, preventing the VM from starting.

The installation and passthrough examples use aarch64. Match the regular VM XML to the host. Use `virt` and `system-serial` on aarch64. On x86_64, use `q35` and `isa-serial` and omit `<gic>`. See section 2.2 of the [regular VM guide](./vm_basics.md) for firmware, image, and QEMU paths.

Refer to [Reference Guide for Creating a Regular VM Using libvirt](./vm_basics.md) to prepare a verified base XML, a separate disk, networking, and hugepage resources, save the XML to `/home/vm-npu-manual.xml`, and set the VM name to `vm-npu-manual`.

> [!NOTE]
> The base XML does not yet contain a UB controller, a UB hostdev, or the `ubmem_vmmu` parameters.

## 2. Binding Devices and Saving the Returned Information

1. Query the available NPUs:

    ```bash
    ubdmctl npu list
    ```

2. Select an unbound device, for example `1-1`, and bind it:

    ```bash
    ubdmctl npu bind --upi 0x000f --ids 1-1
    ```

3. To allocate a paired Hi1825 NIC Virtual Function Entity (VFE) at the same time, add `--need_nic true`. For parameter descriptions, see [CLI User Guide](./cli_userguide.md).

4. Save the returned `bus_guid`, `tid`, `uba`, `size`, and the complete `devices` list. The following is an example of the returned data for a single device:

    ```json
    {
      "bus_guid": "cc08-ffff-0-0-000000-011101ff7e2c0080",
      "tid": 1,
      "uba": 3298534883328,
      "size": 49152,
      "devices": [
        {
          "id": "1-1",
          "guid": "cc08-a002-0-2-000000-0000008405480188",
          "type": "NPU"
        }
      ]
    }
    ```

5. The following examples only illustrate how the preceding data maps to XML. All allocated values must be replaced with the actual output of this binding.

## 3. Field Mapping for the Configuration

| Source | XML Configuration | How to Fill In |
| --- | --- | --- |
| `bus_guid` | The `source/businstance/@guid` of the UB controller | Fill in the value returned by this binding as is. |
| `bus_guid` | The `address/@guid` of the UB controller | Split `bus_guid` by `-`, change the fourth segment to `2`, and leave the other segments unchanged, consistent with the current UBDM XML generation logic. |
| The number of entries in `devices` | The `ports/@num` of the UB controller | Fill in the actual number of devices to be passed through. When a paired NIC is allocated, the number of `NIC_VFE` entries must also be counted. |
| Each `devices[i].guid` | The `source/address/@guid` and `address/@guid` of the corresponding hostdev | Use the GUID of that device entry in both places, not the device ID or the bus instance GUID. |
| Device order `i`, starting from 0 | The `address/@eid` of the hostdev | Increase sequentially starting from `0x2`; `0x1` is already used by the controller. |
| Device order `i`, starting from 0 | The `ports/port/@tport` of the hostdev | Increase sequentially starting from `0`. `index` is fixed at `0`, and `teid` is fixed at `0x1`. |
| The fixed value `1` in this example | The `<iommufds>` element and the `iommufd` attribute of the hostdev | The two must correspond. This value is not the same as the `tid` in the binding output. |
| `tid`, `uba`, `size` | The corresponding parameters of `ubmem_vmmu` | The `uba`, `tid`, and `size` returned by the binding interface. |
| The current host SMBIOS Type 131 | `sysinfo/type131/entry` | Read it from the current host, and convert it according to the rules based on the returned values. For details, see the SMBIOS Type 131 description. |

## 4. Configuring UB Passthrough and SMBIOS Type 131

Add the following nodes to the same `/home/vm-npu-manual.xml`. If a corresponding node already exists, it must be modified or merged; do not add the same controller, device, or parameter twice.

### 4.1 Declaring the Namespace and IOMMUFD

Declare the `qemu` namespace in the root element:

```xml
<domain type='kvm' xmlns:qemu='http://libvirt.org/schemas/domain/qemu/1.0'>
```

Add the following inside `<domain>` at the same level as `<devices>`:

```xml
<iommufds>1</iommufds>
```

### 4.2 Adding the UB Controller, hostdev, and UMMU

Add the following inside the existing `<devices>`, retaining the original configuration for the disk, network, console, and so on:

```xml
<controller type='ub' index='0'>
  <model name='ubc'/>
  <ports num='1'/>
  <alias name='ubc.0'/>
  <source>
    <businstance guid='cc08-ffff-0-0-000000-011101ff7e2c0080'/>
  </source>
  <address type='ub' eid='0x1' guid='cc08-ffff-0-2-000000-011101ff7e2c0080'/>
</controller>

<hostdev mode='subsystem' type='ub' managed='yes' iommufd='1'>
  <driver name='vfio'/>
  <source>
    <address guid='cc08-a002-0-2-000000-0000008405480188'/>
  </source>
  <address type='ub' eid='0x2' guid='cc08-a002-0-2-000000-0000008405480188'/>
  <alias name='ub-0'/>
  <ports num='1'>
    <port index='0' teid='0x1' tport='0'/>
  </ports>
</hostdev>

<iommu model='ummu'/>
```

> [!NOTE]
> Each `devices` record corresponds to one hostdev, and a paired `NIC_VFE` uses the same node structure. For multiple devices, set each GUID, the incrementing `eid` and `tport`, and distinct aliases in the order of the returned list, and adjust the `ports num` of the controller accordingly. For example, when eight devices are returned, the controller has `8` ports, the `eid` of the hostdevs ranges from `0x2` to `0x9`, and `tport` ranges from `0` to `7`.

### 4.3 Adding Device Mapping Parameters

Add the following inside `<domain>` at the same level as `<devices>`:

```xml
<qemu:commandline>
  <qemu:arg value='-device'/>
  <qemu:arg value='ubmem_vmmu,tid=1,uba=3298534883328,size=49152'/>
</qemu:commandline>
```

Replace `tid`, `uba`, and `size` with the values returned by this binding. If other `qemu:commandline` parameters already exist, they must be merged into the same node.

### 4.4 Adding Host Type 131 Information

#### 4.4.1 Purpose and Prerequisites

SMBIOS Type 131 is an OEM extension record used by the product, containing `UB INFO` and server networking information. After this information is provided to the VM, the associated NPU driver installer can detect the server type and select the UB or PCIe driver installation path according to product rules.
This section applies to the openEuler 24.03 LTS SP4 environment with associated components, which requires libvirt and QEMU to support the Type 131 XML fields and present them to the guest.
When `ubdmctl vm create` is used to automatically create an NPU passthrough VM, UBDM currently handles reading, parsing, and supplementing these fields, so users do not need to add them manually.
Users who only bind the NPU to configure XML must convert the host Type 131 information fields and supplement the XML fields.

#### 4.4.2 Reading the Host Record

Run the following on the host:

```bash
dmidecode -t 131 -u
```

The following is an example; the actual fields must be based on the output of the current host:

```output
Handle 0x8300, DMI type 131, 77 bytes
OEM-specific Type
    Header and Data:
        83 4D 00 83 00 01 00 02 00 00 00 00 00 03 00 01
        00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
        00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
        00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
        00 00 00 00 00 00 00 00 00 00 00 00 00
    Strings:
        UB INFO
```

#### 4.4.3 Byte-to-XML Attribute Mapping

Offsets start at the first byte of `Header and Data`, counting from 0. The raw data is displayed in hexadecimal, multi-byte values use little-endian order, and values are converted to decimal strings when written to XML.

| Offset | Example Bytes | Field | Example Value or Meaning | XML Attribute |
| --- | --- | --- | --- | --- |
| `00h` | `83` | Type | `0x83`, that is, Type 131. | Not filled in separately; represented by `<type131>` |
| `01h` | `4D` | Length | The total table length is 77 bytes. | Not filled in |
| `02h` to `03h` | `00 83` | Handle | Table identifier. | Not filled in |
| `04h` | `00` | Flag | In this example, BMC information is obtained successfully; UBDM currently accepts only the value `00`. | `flag='0'` |
| `05h` to `06h` | `01 00` | PodId | `0x0001`, that is, networking ID `1`. | `pod_id='1'` |
| `07h` | `02` | SlotId | The ID of the server in the network is `2`. | `slot_id='2'` |
| `08h` | `00` | Mesh_Type | This example corresponds to an 8P intelligent computing scenario; other values are subject to product definitions. | `mesh_type='0'` |
| `09h` to `0Ch` | `00 00 00 00` | SuperPodId | Reserved field | `super_pod_id='0'` |
| `0Dh` to `0Eh` | `03 00` | ServedIndex | `0x0003`, that is, the global SuperPoD number `3`. | `served_index='3'` |
| `0Fh` | `01` | TypeName | String index `1`, pointing to `UB INFO` in the string area. | Always write `type_name='UB INFO'`; do not fill in the index number. |
| `10h` to `4Ch` | All `00` | Reserved | 61 bytes of reserved data. | UBDM currently does not map it to any XML attribute. |

For example, `01 00` of `PodId` must be interpreted as `0x0001` in little-endian order and converted to the decimal value `1`. In this example, the raw value of `Mesh_Type` is `00`, corresponding to `mesh_type='0'`.

#### 4.4.4 Filling In the XML

Based on the preceding output, add the following SMBIOS information inside `<domain>`, and set the `smbios` mode in the existing `<os>`.

```xml
<domain type='kvm'>
  <seclabel type="none"></seclabel>
  <sysinfo type='smbios'>
    <type131>
      <entry flag='0' pod_id='1' slot_id='2' mesh_type='0'
             super_pod_id='0' served_index='3' type_name='UB INFO'/>
    </type131>
  </sysinfo>
  <os firmware='efi'>
    <smbios mode='sysinfo'/>
  </os>
</domain>
```

If a SMBIOS `sysinfo` section already exists, merge only the `<type131>` element into it and retain its other existing fields. Do not replace the entire `<os>`; the verified machine type, firmware, boot order, and other configurations must be retained.

#### 4.4.5 Verifying in the VM

1. After defining and starting the VM, run the following as the root user in the VM:

    ```bash
    dmidecode -t 131 -u
    ```

2. Confirm that a Type 131 record exists and check whether Flag, PodId, SlotId, Mesh_Type, SuperPodId, ServedIndex, and `UB INFO` correspond to the host fields that were filled in. Values are interpreted in little-endian order, and unmapped content such as Handle and the reserved area is not required to be byte-for-byte identical.

3. Merely seeing `<type131>` when you run `virsh dumpxml` on the host cannot replace actual verification by reading the record inside the VM. If there is no record in the VM, the XML configuration and whether the associated libvirt/QEMU supports this extension must be checked first. If the record is correct but the driver installation path is still not as expected, the HDK version and product compatibility requirements must be checked.

#### 4.4.6 OpenStack Scenario

This subsection applies only to Nova versions that have integrated the adaptation for reading Type 131 and injecting it into XML. The UBDM manual creation flow does not require Nova configuration.
Nova must have code to read the host record and generate the corresponding XML, and libvirt/QEMU must also support the Type 131 extension. Simply adding a rootwrap filter rule will not make an unadapted Nova automatically inject Type 131.

1. Depending on the provided compatible Nova deployment method, you can configure rootwrap authorization for the read command:

    ```bash
    mkdir -p /etc/nova/rootwrap.d
    vi /etc/nova/rootwrap.d/ubs_dmidecode.filters
    ```

2. Write the following content:

    ```ini
    [Filters]
    dmidecode: CommandFilter, dmidecode, root
    ```

3. Confirm that `dmidecode` is installed on the host, that the Nova rootwrap configuration includes the preceding filter file directory, and that the command invocation is consistent with the compatible adaptation. After saving, run the following during a maintenance window in which the compute service can be restarted:

    ```bash
    systemctl restart openstack-nova-compute
    ```

The preceding service name is only an example from an associated deployment. When VMs are created later, the adapted Nova will read and inject Type 131. Existing VMs will not be updated automatically merely because the compute service was restarted. After creation, verification must still be performed in the VM according to [Verifying in the VM](#445-verifying-in-the-vm).

## 5. Defining, Starting, and Verifying

After saving the XML, run the following:

```bash
virsh define /home/vm-npu-manual.xml
virsh start vm-npu-manual
virsh list --all
virsh dumpxml vm-npu-manual
ubdmctl npu list
```

Confirm that the VM is running and that the device is still bound to this `bus_guid`, then log in to the VM and install the driver and verify the NPU function according to the product compatibility instructions.

## 6. Cleaning Up the VM and Device Binding

If definition or startup fails, the VM and device states must be checked first, and then you can retry after correction or clean up according to this section. Do not allocate an already bound device again.

When it is no longer needed, shut down the VM normally, confirm that its state is `shut off`, and then undefine it:

```bash
virsh shutdown vm-npu-manual
virsh domstate vm-npu-manual
virsh undefine vm-npu-manual
```

If the VM has a separate NVRAM, choose whether to retain or delete it as prompted.

After confirming that the VM no longer uses the device, unbind it with the original `bus_guid` saved during binding. Replace the following `BUS_GUID` with the actual value:

```bash
ubdmctl npu unbind --bus_guid BUS_GUID
ubdmctl npu list
```
