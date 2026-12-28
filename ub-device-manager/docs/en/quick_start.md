# ub-device-manager Quick Start

This document describes the basic workflow, from building from source to creating the first NPU passthrough VM.

The example VM specifications are as follows:

| Item | Configuration |
| --- | --- |
| Operating system | openEuler 24.03 LTS SP4 aarch64 |
| CPU | 16 vCPU |
| Memory | 16 GiB, using 2 MiB hugepages |
| Disk | qcow2 system disk |
| Network | libvirt `default` network |
| NPU | 1 |

Unless otherwise specified, run all commands in this document on the host as the root user.

## 1. Prerequisites

The host must meet the following requirements:

- Use openEuler 24.03 LTS SP3 or later with the aarch64 architecture.
- Python 3.11 is installed.
- Basic tools such as Git and xz are installed.
- The NPU driver provided with the product is installed.
- If Hi1825 NIC passthrough is also required, the NIC driver provided with the product is installed.
- UBS Engine and its associated software are obtained.
- The QEMU, libvirt, and aarch64 UEFI firmware that match the operating system and support UB passthrough are obtained.
- The software repository corresponding to the operating system version is configured.

## 2. Building and Installing

### 2.1 Obtaining the Source Code

Clone the `master` branch of the ubs-virt repository and go to the ub-device-manager directory:

```bash
git clone -b master https://atomgit.com/openeuler/ubs-virt.git
cd ubs-virt/ub-device-manager
```

### 2.2 Installing Dependencies

1. Install the build and basic tools:

    ```bash
    dnf install -y rpm-build tar gzip sudo dmidecode
    ```

2. No manual pip installation is required for the Python runtime dependencies: the RPM declares the dependencies through `Requires`. When installing the RPM with `dnf install` or `yum install`, the dependencies are installed automatically. If you use `rpm -ivh`, first ensure that the prerequisites are installed as described in section 2.2.5 of the [Installation and Deployment Guide](./install.md).

### 2.3 Building the RPM

1. Run the build:

    ```bash
    bash build_rpm.sh
    ```

2. After the build, view the generated package:

    ```bash
    ls -lh output/ub-device-manager-*.aarch64.rpm
    ```

### 2.4 Installing the RPM

1. Confirm that the matched package is the target version, and then install it with dnf or yum (recommended; dependencies are installed automatically):

    ```bash
    dnf install -y ./output/ub-device-manager-*.aarch64.rpm
    ```

    If all prerequisites have been installed, you can also use:

    ```bash
    rpm -ivh output/ub-device-manager-*.aarch64.rpm
    ```

2. Check the installation result:

    ```bash
    rpm -q ub-device-manager
    ```

3. The installation creates the `ub-device-manager` service account and installs the program, configuration file, and systemd service file.

4. For details, see the [Build Guide](./build.md) and the [Installation and Deployment Guide](./install.md).

## 3. Preparing Drivers and Dependency Services

### 3.1 Checking Host Kernel Drivers

1. Check the NPU driver:

    ```bash
    npu-smi info
    ```

    Confirm that the host NPU information is displayed correctly.

2. Load the kernel modules related to UB passthrough:

    ```bash
    modprobe ubmempfd
    modprobe vfio-ub
    ```

3. Check whether the modules are loaded:

    ```bash
    lsmod | grep -E 'ubmempfd|vfio_ub'
    ```

### 3.2 Installing and Configuring libvirt and QEMU

If you have already built and installed QEMU and libvirt from source following the deployment guide, skip the installation command in step 1. Install `python3-libvirt` and `edk2-aarch64` if needed, then continue with the configuration. Ensure that `/usr/bin/qemu-system-aarch64` points to the QEMU build that supports UB passthrough.

1. Install the virtualization components and UEFI firmware:

    ```bash
    dnf install -y 'libvirt*' 'qemu*' edk2-aarch64 python3-libvirt
    ```

2. Edit the libvirt configuration file:

    ```bash
    vi /etc/libvirt/libvirtd.conf
    ```

3. Set the following configuration items. If an item with the same name already exists, modify the original configuration instead of adding a duplicate:

    ```ini
    auth_unix_rw = "none"
    log_level = 2
    log_outputs = "2:file:/var/log/libvirt/libvirtd.log"
    ```

4. Edit the QEMU configuration file:

    ```bash
    vi /etc/libvirt/qemu.conf
    ```

5. Set the following configuration items and retain the device access configuration required by this example:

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

6. After the configuration is complete, start the libvirtd service. If the service is already running, it must be restarted during a maintenance window that allows a restart to load the configuration:

    ```bash
    systemctl restart libvirtd
    ```

7. Check the service status:

    ```bash
    systemctl status libvirtd --no-pager
    ```

8. Confirm that the status is `active (running)`. Run the following command to check the basic management functions:

    ```bash
    virsh list --all
    ```

    If the command returns the VM list correctly (an empty list is allowed), the basic libvirt management functions are available.

### 3.3 Installing UBS Engine and Its Dependencies

1. Install the UBS Engine software package required for Ascend scenarios:

    ```bash
    export ENABLE_AI=true
    dnf install -y ubs-engine
    ```

2. Install the client runtime libraries, UBS Engine Python API, and dependent tools:

    ```bash
    dnf install -y ubs-engine-client-libs python3-ubs-engine ipmitool
    ```

### 3.4 Configuring Access Permissions and Starting ub-device-manager

1. The default configuration file of ub-device-manager is:

    ```output
    /etc/ub_device_manager/ub_device_manager.toml
    ```

2. For descriptions of the configuration items, see the [Configuration File](./configuration.md). The `auth_unix_rw = "none"` setting of libvirt must already have been configured as described in [Installing and Configuring libvirt and QEMU](#32-installing-and-configuring-libvirt-and-qemu) and have taken effect after a restart. Check this in existing environments as well. For configuration details, see the [Installation and Deployment Guide](./install.md#222-installing-virtualization-components).

3. Add the `ub-device-manager` service account to the `ubse` group:

    ```bash
    usermod -aG ubse ub-device-manager
    ```

4. Edit the UBS Engine permission configuration file:

    ```bash
    vi /etc/ubse/ubse_auth_default.conf
    ```

5. Add the following content to the existing `[auth.user.default]` configuration section. If the user already exists, check and modify the original configuration instead of adding a duplicate:

    ```ini
    ub-device-manager = default_op
    ```

6. After the configuration is complete, restart the UBS Engine service to apply the authorization configuration:

    ```bash
    systemctl restart ubse
    systemctl status ubse --no-pager
    ```

7. Start ub-device-manager and configure it to start on boot:

    ```bash
    systemctl daemon-reload
    systemctl enable --now ub-device-manager
    systemctl status ub-device-manager --no-pager
    ```

    > [!NOTE]
    > If ub-device-manager is already running, run `systemctl restart ub-device-manager` after modifying the configuration or user group.

8. Query NPU devices:

    ```bash
    ubdmctl npu list
    ```

    Confirm that the command runs successfully and that you can view the device ID, GUID, and binding status. An empty `bus_guid` indicates that the device is currently unbound.

### 3.5 Checking Type 131 Information in the SMBIOS Table

> [!NOTE]
> Before creating an NPU passthrough VM, ensure that the Type 131 information in the host SMBIOS table meets the requirements.
Run the following dmidecode command to read the record with type number 131 in the SMBIOS table.

```text
dmidecode -t 131
```

Ensure that the command produces output and that, in the Header and Data content of the output fields, the fifth byte is 00 instead of FF.

Example output:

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

> [!NOTE]
>
> In the example output, the fifth byte in the Header and Data content is 00.
> In the SMBIOS Header and Data, the fifth byte is the Flag field, indicating the BMC retrieval result. 00 indicates successful retrieval and FF indicates failed retrieval. Ensure that BMC retrieval succeeds; otherwise, the subsequent NPU passthrough VM creation process will be affected.

## 4. Preparing the Image, Network, and Base XML

### 4.1 Preparing the System Image

Based on the VM operating system requirements, obtain the qcow2 image archive of the corresponding version from the openEuler official website. This example uses the [openEuler 24.03 LTS SP4 aarch64 image](https://repo.openeuler.org/openEuler-24.03-LTS-SP4/virtual_machine_img/aarch64/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz).

1. Create a directory for storing the image:

    ```bash
    mkdir -p /home/image
    ```

2. Upload the downloaded image archive to this directory. After confirming that the file exists, decompress it:

    ```bash
    ls -lh /home/image/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz
    xz -d /home/image/openEuler-24.03-LTS-SP4-aarch64.qcow2.xz
    ```

3. Copy the decompressed image as a dedicated disk for the VM:

    ```bash
    mkdir -p /var/lib/libvirt/images
    cp /home/image/openEuler-24.03-LTS-SP4-aarch64.qcow2 \
      /var/lib/libvirt/images/vm-npu.qcow2
    ```

The initial login account, password, or SSH key configuration method of the image is subject to the official openEuler image documentation.

### 4.2 Preparing the Virtual Network

1. View the virtual network:

    ```bash
    virsh net-list --all
    ```

2. This example uses the `default` network. The following example output indicates that the network is started and configured to start automatically:

    ```text
    Name      State    Autostart   Persistent
    --------------------------------------------
    default   active   yes         yes
    ```

3. If the network does not exist or is not started, prepare the network as described in the [Reference Guide for Creating a Regular VM Using libvirt](vm_basics.md).

### 4.3 Preparing the Base XML

> [!NOTE]
>
> We recommend using `--xml_path` with an absolute path on the host, for example `/home/vm-npu.xml`. Relative paths are resolved from the service process's working directory.
>
> The file can be in any directory where the `ub-device-manager` service account has execute permission on each parent directory and read permission on the file. **Avoid paths under `/root` because the service account typically cannot access that directory.**
>
> Alternatively, pass the XML content via `--xml_text`. Specify only one of the two options.

**Required settings for aarch64 NPU passthrough VMs**

- Set `<emulator>/usr/bin/qemu-system-aarch64</emulator>` under `<devices>`. This path selects the QEMU build that supports UB passthrough even when the host has multiple QEMU versions.
- Add `<seclabel type="none"></seclabel>` directly under `<domain>`, alongside `<devices>`, to disable libvirt security label confinement for this VM. Without this setting, QEMU may be denied access to `/dev/ubmempfd` and fail to start the VM.

The base XML configuration of this example is as follows:

| Configuration Item | Value |
| --- | --- |
| VM name | `vm-npu` |
| Number of vCPUs | `16` |
| Memory | `16 GiB` |
| Hugepage size | `2 MiB` |
| Disk path | `/var/lib/libvirt/images/vm-npu.qcow2` |
| Network | `default` |

Create and edit the VM XML file:

```bash
vi /home/vm-npu.xml
chown root:ub-device-manager /home/vm-npu.xml
chmod 0640 /home/vm-npu.xml
```

The example uses aarch64 (ARM64) base XML. Run `uname -m` to check the host architecture. For a regular VM without NPU passthrough, you can adjust `<emulator>` to match the installed QEMU path.

| Setting | aarch64 (ARM64) | x86_64 (64-bit x86) |
| --- | --- | --- |
| `<type>` under `<os>` | `<type arch='aarch64' machine='virt'>hvm</type>` | `<type arch='x86_64' machine='q35'>hvm</type>` |
| `<features>` | Keep `<acpi/>` and `<gic version='3'/>` | Keep `<acpi/>` and remove `<gic>` |
| `<target>` under `<serial>` | `<target type='system-serial' port='0'/>` | `<target type='isa-serial' port='0'/>` |
| `<emulator>` path | `/usr/bin/qemu-system-aarch64` | `/usr/bin/qemu-system-x86_64` |
| UEFI firmware | ARM64 UEFI | OVMF |

Keep `<os firmware='efi'>` and `<console>` on both architectures. Install matching UEFI firmware and use a UEFI-bootable disk image for the host architecture. Set `<source file='…'/>` under `<disk>` to the actual disk image path on the host. The x86_64 settings apply only to regular VMs.

Adapt the following XML and save the file:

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
    <emulator>/usr/bin/qemu-system-aarch64</emulator>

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

## 5. Allocating 2 MiB Hugepages

16 GiB of memory requires 8192 2 MiB hugepages. In an example environment with no other hugepage workloads, run the following commands:

```bash
echo 8192 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages
cat /sys/kernel/mm/hugepages/hugepages-2048kB/free_hugepages
```

Confirm that the number of free hugepages is at least 8192. `nr_hugepages` sets the target total number of pages. If the host already has other hugepage workloads, their requirements must be combined in the calculation.

## 6. Creating an NPU Passthrough VM

### 6.1 Querying Available Devices

```bash
ubdmctl npu list
```

Select an unbound device from the returned results, for example, `1-1`.

### 6.2 Creating a VM

Choose one of the following two methods.

- Method 1: Specify one NPU.

    ```bash
    ubdmctl vm create \
      --xml_path /home/vm-npu.xml \
      --upi 0x000f \
      --npu_ids 1-1
    ```

    Replace `1-1` with the actual device ID.

- Method 2: Do not specify a device ID. The system automatically selects one idle NPU.

    ```bash
    ubdmctl vm create \
      --xml_path /home/vm-npu.xml \
      --upi 0x000f \
      --npu_count 1
    ```

> [!NOTE]
> `--upi` defaults to `0x0001`. For isolation, specify the assigned identifier from `0x0001` to `0x0fff`.

If you also need to allocate the Hi1825 smart NIC Virtual Function Entity (VFE) paired with the NPU, add the following parameter to the creation command:

```text
--need_nic true
```

## 7. Verifying the Creation Result

Perform the following steps:

1. Check the VM status:

    ```bash
    virsh list --all
    ```

2. Check the device binding status and confirm that the `bus_guid` field of the passthrough device is not empty.

    ```bash
    ubdmctl npu list
    ```

3. Connect to the VM console:

    ```bash
    virsh console vm-npu
    ```

    Perform the following operations inside the VM: wait for the operating system to finish booting, press Enter to display the login prompt, and then log in with the account configured in the image. The initial account and authentication method are subject to the official openEuler image documentation. Use `Ctrl+]` to exit the console.

4. To log in through SSH, the VM network, SSH service, and authentication method must be configured based on the actual environment.

5. Successful VM creation does not mean that the NPU driver inside the VM is ready. After logging in to the VM, install the HDK (Hardware Developer Kit) driver provided with the server product and verify the NPU functions as described in the accompanying documentation.

## 8. Deleting the Example VM

When it is no longer needed, run the following command on the host:

```bash
ubdmctl vm delete vm-npu
```

> [!NOTE]
> VM deletion and the unbinding of the associated devices must be performed through ub-device-manager.
> Running only `virsh undefine` does not call UBS Engine to release the device bindings.
