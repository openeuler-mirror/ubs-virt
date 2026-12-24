# Reference Guide for Creating a Regular VM Using libvirt

> [!NOTE]
>
> This document is intended to help users with no virtualization experience quickly get started with libvirt, the basic virtualization software. Experienced virtualization developers and operators can skip this document.

This document uses openEuler 24.03 LTS SP4 aarch64 as an example to describe how to use libvirt to create a regular virtual machine (VM) and how to configure hugepage memory and NUMA.

First complete the creation, login, and network verification of a regular VM, and then add UnifiedBus (UB) devices by referring to the NPU passthrough guide.

The commands in this document are executed as the root user by default.

## 1. Preparing the Environment

### 1.1 Checking the Virtualization Environment

Install QEMU, libvirt, virsh, and UEFI firmware for the host architecture. The commands below use aarch64. On x86_64, use `qemu-system-x86_64`, OVMF, and an x86_64 disk image. Adjust paths to match your installation.

1. Run the following commands on the host:

    ```bash
    qemu-system-aarch64 --version
    virsh --version

    systemctl start libvirtd
    virsh -c qemu:///system list --all
    ```

2. Subsequent `virsh` commands all connect to the system-level libvirt:

    ```bash
    export LIBVIRT_DEFAULT_URI=qemu:///system
    ```

3. Check the QEMU path and firmware options reported by libvirt:

    ```bash
    ls -l /usr/bin/qemu-system-aarch64
    virsh domcapabilities --virttype kvm
    ```

4. Check that the `firmware` options under `<os>` include `efi`. Set `<emulator>` to the installed QEMU path.

### 1.2 Preparing the System Image

Download the openEuler 24.03 LTS SP4 aarch64 qcow2 system image on your own and upload it to `/home/images/` on the host.

The following example assumes that the image file is:

```text
/home/images/openEuler-24.03-LTS-SP4-aarch64.qcow2
```

1. If the downloaded file is compressed with `.xz`, decompress it first:

    ```bash
    xz -dk /home/images/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz
    ```

2. Copy a separate disk for the VM to avoid directly modifying the original image:

    ```bash
    mkdir -p /var/lib/libvirt/images

    cp /home/images/openEuler-24.03-LTS-SP4-aarch64.qcow2 \
      /var/lib/libvirt/images/vm-base.qcow2
    ```

3. View the disk information:

    ```bash
    qemu-img info /var/lib/libvirt/images/vm-base.qcow2
    ```

4. To expand the virtual disk capacity to 100 GiB, run the following command before starting the VM:

    ```bash
    qemu-img resize /var/lib/libvirt/images/vm-base.qcow2 100G
    ```

    > [!NOTE]
    > You can adjust the disk capacity based on actual conditions. This command only expands the virtual disk capacity; the partitions and file systems inside the VM must be expanded separately.

### 1.3 Preparing the Virtual Network

This document uses the libvirt `default` NAT network: the VM communicates with the host through a virtual bridge and accesses external networks through host forwarding.

1. Check the network:

    ```bash
    virsh net-list --all
    ```

   - If the `default` network exists but is not started, run the following commands:

     ```bash
     virsh net-start default
     virsh net-autostart default
     ```

   - If it does not exist, you can create a `/home/default-network.xml` file:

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

2. Confirm that `192.168.44.0/24` does not conflict with existing networks and that no other network uses `virbr0`, and then run the following commands:

    ```bash
    virsh net-define /home/default-network.xml
    virsh net-start default
    virsh net-autostart default
    ```

3. If the network already exists and is running properly, you do not need to create it again, and you must not directly modify the bridge in use.

## 2. Preparing the Base XML

First create a VM with 16 vCPUs and 16 GiB of regular memory. After confirming that it can start and you can log in, configure hugepages and NUMA.

### 2.1 Basic Concepts

| Concept | Brief Description |
| --- | --- |
| QEMU/KVM | QEMU provides virtual hardware, and KVM provides hardware virtualization capabilities in the kernel. |
| libvirt / virsh | libvirt manages VMs, and `virsh` is a command-line tool that calls libvirt. |
| XML | A file that describes the CPU, memory, disks, network, and other configurations of a VM. |
| vCPU | A logical CPU visible to the VM. The configured number does not mean that an equal number of host physical cores are automatically exclusively occupied. |
| Socket / Core / Thread | These terms indicate the processor socket, core, and hardware thread, respectively. The topology displayed in a VM can differ from that of the host. |
| NUMA | Divides CPUs and memory into multiple nodes. A CPU accessing the memory of its own node is generally more beneficial to performance. |

### 2.2 XML Example

> **Required for regular VMs.** Add `<seclabel type="none"></seclabel>` as a direct child of `<domain>` in the base XML. Without this setting, QEMU may be denied access to the `ubmempfd` device node `/dev/ubmempfd`, preventing the VM from starting.

The regular VM example uses aarch64 (ARM64). Run `uname -m` on the host. If it returns `x86_64`, adapt the XML using the right column.

| Setting | aarch64 (ARM64) | x86_64 (64-bit x86) |
| --- | --- | --- |
| `<type>` under `<os>` | `<type arch='aarch64' machine='virt'>hvm</type>` | `<type arch='x86_64' machine='q35'>hvm</type>` |
| `<features>` | Keep `<acpi/>` and `<gic version='3'/>` | Keep `<acpi/>` and remove `<gic>` |
| `<target>` under `<serial>` | `<target type='system-serial' port='0'/>` | `<target type='isa-serial' port='0'/>` |
| `<emulator>` example path | `/usr/bin/qemu-system-aarch64` | `/usr/bin/qemu-system-x86_64` |
| UEFI firmware | ARM64 UEFI | OVMF |

Keep `<os firmware='efi'>` and `<console>` on both architectures. Install matching UEFI firmware and use a UEFI-bootable disk image for the host architecture. Set `<emulator>` and the disk's `<source file='…'/>` to the actual paths on the host. The x86_64 settings cover regular VMs only. The NPU passthrough examples use aarch64.

Create `/home/vm-base.xml` on the host:

```xml
<domain type='kvm'>
  <name>vm-base</name>
  <seclabel type="none"></seclabel>

  <!-- 16 GiB memory -->
  <memory unit='GiB'>16</memory>
  <currentMemory unit='GiB'>16</currentMemory>

  <!-- 16 vCPUs -->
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

The main configuration items are described as follows:

| Configuration | Description |
| --- | --- |
| `<name>` | The VM name. It must be unique on the same host. |
| `<memory>` and `<currentMemory>` | Both are set to 16 GiB in this example. |
| `<vcpu>` | The number of vCPUs of the VM. |
| `host-passthrough` | Exposes host CPU features to the VM. |
| `<os firmware='efi'>` | libvirt selects UEFI firmware for the architecture and machine type. |
| `<disk>` | The VM disk. This example uses a separate qcow2 file. |
| `<interface>` | A regular virtio virtual NIC connected to the `default` network. It does not involve smart NIC passthrough. |
| `<console>` | Used to connect to the serial console through `virsh console`. |

> [!NOTE]
> When creating multiple VMs, you must use different names and separate disk files.

## 3. Creating, Logging In, and Verifying

### 3.1 Defining and Starting the VM

Run the following commands on the host:

```bash
virsh define /home/vm-base.xml
virsh start vm-base
virsh list --all
```

`define` saves the VM configuration, and `start` starts the VM.

### 3.2 Logging In Through the Console

Run the following command:

```bash
virsh console vm-base
```

After the connection is established, press Enter and log in using the account configured in the image.

To exit the console, use `Ctrl+]`. This operation does not shut down the VM.

Whether the console displays content depends on whether the corresponding serial output and login service are enabled in the VM operating system. Adding a console node to the XML alone does not guarantee that a login prompt appears.

### 3.3 Viewing the IP Address and Using SSH

After the DHCP client is enabled in the image, the VM can usually obtain an address from the `default` network.

View the DHCP leases on the host:

```bash
virsh net-dhcp-leases default
```

You can also view the address in the VM:

```bash
ip -br addr
ip route
```

Assuming that the VM obtains `192.168.44.100`, connect from the host:

```bash
ssh root@192.168.44.100
```

The actual user name depends on the image configuration. To use SSH, the SSH service in the VM must be started, the authentication method must be valid, and the corresponding network traffic must be allowed.

Such NAT network addresses are generally used for the host to connect to the VM. For a PC to connect to this address directly, additional routing, a jump host, or port forwarding configuration is required.

### 3.4 Verifying the Network

Run the following commands in the VM:

```bash
ip route
getent hosts repo.openeuler.org
curl -I https://repo.openeuler.org
```

If the host requires a proxy to access external networks, the VM must also be configured with an accessible proxy address, for example:

```bash
export http_proxy=http://proxy_address:port
export https_proxy=http://proxy_address:port
```

The proxy address must be accessible from the VM; you cannot directly copy `127.0.0.1` from the host. The proxy environment variables set on the host are not automatically passed to the VM.

## 4. Configuring Hugepage Memory and NUMA

Perform the following operations after the regular VM is successfully verified.

1. Shut down the VM normally and confirm that its state is `shut off`:

    ```bash
    virsh shutdown vm-base
    virsh domstate vm-base
    ```

2. After modifying `/home/vm-base.xml`, you must run `virsh define` again and then start the VM.

### 4.1 Configuring Hugepage Memory

Hugepages must be reserved on the host in advance. Using 1 GiB hugepages is recommended. If the environment does not support 1 GiB hugepages or cannot meet the allocation requirements, use 2 MiB hugepages.

Choose one of the following two specifications. The following uses 16 GiB of memory as an example:

| Hugepage Specification | Required Number of Pages |
| --- | --- |
| 1 GiB | 16 |
| 2 MiB | 8192 |

The following settings specify the target total number of pages in the page pool, not the number of pages to add. If the host already runs other hugepage VMs, you must calculate the resource requirements together.

#### Option 1: 1 GiB Hugepages

On the host, run the following commands:

```bash
echo 16 > /sys/kernel/mm/hugepages/hugepages-1048576kB/nr_hugepages

cat /sys/kernel/mm/hugepages/hugepages-1048576kB/nr_hugepages
cat /sys/kernel/mm/hugepages/hugepages-1048576kB/free_hugepages
```

In the XML, add the following at the same level as `<memory>`:

```xml
<memoryBacking>
  <hugepages>
    <page size='1048576' unit='KiB'/>
  </hugepages>
</memoryBacking>
```

#### Option 2: 2 MiB Hugepages

On the host, run the following commands:

```bash
echo 8192 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages

cat /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages
cat /sys/kernel/mm/hugepages/hugepages-2048kB/free_hugepages
```

Add the following in the XML:

```xml
<memoryBacking>
  <hugepages>
    <page size='2048' unit='KiB'/>
  </hugepages>
</memoryBacking>
```

If the actual number of reserved pages is insufficient, the VM cannot be started directly. In particular, 1 GiB hugepages may fail to be allocated at runtime due to insufficient contiguous memory, so you must adjust the resources or reserve them at boot time.

The preceding commands configure hugepages at runtime. After the host is restarted, you must reconfigure them or set persistent reservation.

#### Checking Hugepage Mounts

1. The host must provide a hugetlbfs mount of the corresponding specification:

    ```bash
    findmnt -t hugetlbfs
    ```

2. If the selected specification is not mounted, you can run one of the following sets of commands as needed:

   - 1 GiB hugepages

      ```bash
      mkdir -p /dev/hugepages-1G
      mount -t hugetlbfs -o pagesize=1G none /dev/hugepages-1G
      ```

   - 2 MiB hugepages

      ```bash
      mkdir -p /dev/hugepages-2M
      mount -t hugetlbfs -o pagesize=2M none /dev/hugepages-2M
      ```

3. Ensure that libvirt/QEMU can discover and access the corresponding mount points. If the system still reports that no hugepage mount is found after the mount is complete, you must check the hugepage directory configuration of the corresponding libvirt.

### 4.2 Configuring Dual NUMA

The NUMA configuration must be based on the actual host topology. Do not directly copy CPU numbers.

View the topology on the host:

```bash
lscpu
lscpu -e=CPU,NODE,SOCKET,CORE
numactl --hardware
```

The following only demonstrates the configuration method. It assumes the following:

- Host NUMA node 0 contains CPUs 0 to 7.
- Host NUMA node 1 contains CPUs 8 to 15.
- Both nodes have sufficient available memory.
- The VM uses 16 vCPUs and 16 GiB of memory, and each VM NUMA node is allocated 8 vCPUs and 8 GiB of memory.

**Modifying the CPU Configuration**

Replace the `<cpu .../>` element in the original XML with the following. Here, `cpus` indicates the vCPU numbers of the VM.

```xml
<cpu mode='host-passthrough' check='none'>
  <numa>
    <cell id='0' cpus='0-7' memory='8' unit='GiB'/>
    <cell id='1' cpus='8-15' memory='8' unit='GiB'/>
  </numa>
</cpu>
```

**Adding Memory Binding**

Add host memory binding at the same level as `<cpu>`. Here, `cellid` is the VM NUMA node ID and `nodeset` is the host NUMA node ID.

```xml
<numatune>
  <memory mode='strict' nodeset='0-1'/>
  <memnode cellid='0' mode='strict' nodeset='0'/>
  <memnode cellid='1' mode='strict' nodeset='1'/>
</numatune>
```

**Adding CPU Binding**

Add the CPU binding:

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

> [!NOTE]
> `vcpu` is the CPU number of the VM, and `cpuset` is the logical CPU number of the host. CPU pinning itself does not prevent other host processes from using these CPUs.

**Hugepage Memory Configuration**

When dual NUMA uses hugepages at the same time, you must reserve sufficient hugepages on the corresponding host nodes respectively. For example, provide 8 GiB on each node:

- Using 1 GiB hugepages: 8 pages on each node

    ```bash
    echo 8 > /sys/devices/system/node/node0/hugepages/hugepages-1048576kB/nr_hugepages
    echo 8 > /sys/devices/system/node/node1/hugepages/hugepages-1048576kB/nr_hugepages
    ```

- Using 2 MiB hugepages: 4096 pages on each node

    ```bash 
    echo 4096 > /sys/devices/system/node/node0/hugepages/hugepages-2048kB/nr_hugepages
    echo 4096 > /sys/devices/system/node/node1/hugepages/hugepages-2048kB/nr_hugepages
    ```

Choose one of the two specifications based on your requirements, and check `free_hugepages` on the corresponding nodes. With strict memory binding, free hugepages on other host nodes cannot replace those on the target node.

### 4.3 Applying and Checking the Configuration

Run the following commands on the host:

```bash
virsh define /home/vm-base.xml
virsh start vm-base

virsh vcpupin vm-base
virsh numatune vm-base
```

Check in the VM:

```bash
lscpu
free -h
```

Using hugepages for VM memory on the host does not mean that hugepages are automatically configured inside the VM.

## 5. Common Operations and Troubleshooting

### 5.1 Common Commands

| Operation | Command |
| --- | --- |
| View all VMs | `virsh list --all` |
| View the status | `virsh domstate vm-base` |
| View the current XML | `virsh dumpxml vm-base` |
| Start | `virsh start vm-base` |
| Shut down normally | `virsh shutdown vm-base` |
| Force stop | `virsh destroy vm-base` |
| Undefine | `virsh undefine vm-base` |

**Precautions**

1. `shutdown` requires waiting for the VM to complete the shutdown process. `destroy` is equivalent to a forced power-off and may cause unsaved data loss.

2. You must shut down the VM before undefining it. For a VM with a separate NVRAM, you may also need to handle the NVRAM as prompted during deletion.

3. The preceding undefine command does not delete the qcow2 disk file.

4. After a regular VM can start, log in, and access the network normally, you can use the corresponding XML as the base configuration for NPU passthrough.

5. For NPU passthrough, ub-device-manager supplements the passthrough configurations of the bus instance and related UB Virtual Function Entities (VFEs). For specific operations, see the NPU passthrough guide. To delete an NPU passthrough VM created by ub-device-manager, you must use its deletion command to clean up the VM and the bound UB device resources.
