# ub-device-manager Installation and Deployment Guide

## 1. Environment Requirements

The commands in this document are executed as the root user by default and apply to RPMs built with Python 3.11.

| Item | Requirement |
| --- | --- |
| Product | Atlas 850E server / Atlas 950 SuperPoD server |
| Operating system | openEuler 24.03 LTS SP4 |
| Architecture | aarch64 |
| Python | Python 3.11 |
| Software package | `ub-device-manager-*.aarch64.rpm` |
| Dependencies | `libvirt virtualization component`, `QEMU virtualization component`, `python3-libvirt`, `edk2-aarch64`, `ubs-engine` |

Before use, install a working UB Service Core Engine (UBS Engine) and the associated QEMU and libvirt virtualization components that support UnifiedBus (UB) passthrough, among others.

Ensure that the preceding environment meets the requirements. This document focuses on installing ub-device-manager and its dependencies. For the specific installation steps of product-specific drivers and the operating system, see the relevant documentation.

## 2. Checking and Installing Dependencies

### 2.1 Checking Dependencies

#### 2.1.1 Checking Virtualization Components

To check whether the QEMU and libvirt virtualization components are installed, run the following command:

```bash
rpm -q qemu libvirt python3-libvirt libvirt-client libvirt-devel
```

Example output:

```output
qemu-8.2.0-93.oe2403sp3.aarch64
libvirt-9.10.0-45.oe2403sp4.aarch64
python3-libvirt-9.10.0-2.oe2403sp4.aarch64
libvirt-client-9.10.0-45.oe2403sp4.aarch64
libvirt-devel-9.10.0-45.oe2403sp4.aarch64
```

#### 2.1.2 Checking UBS Engine

To check whether UBS Engine and related software packages are installed, run the following command:

```bash
rpm -q ubs-engine ubs-engine-client-libs python3-ubs-engine ipmitool
```

Example output:

```output
ubs-engine-1.0.1-1.aarch64
ubs-engine-client-libs-1.0.1-1.aarch64
python3-ubs-engine-1.0.1-1.noarch
ipmitool-1.8.18-24.oe2403sp4.aarch64
```

#### 2.1.3 Checking Basic Tools

To check whether the required basic tools are installed, run the following command:

```bash
rpm -q sudo dmidecode
```

Example output:

```output
sudo-1.9.15p5-8.oe2403sp4.aarch64
dmidecode-3.5-4.oe2403sp4.aarch64
```

#### 2.1.4 Checking Python Dependencies

1. Run the following command to check whether the Python runtime dependencies of ub-device-manager are installed:

    ```bash
    python3.11 -c \
    "import fastapi, uvicorn, pydantic, httpx, typer, rich, yaml, defusedxml; print('Python dependencies available')"
    ```

2. If the output contains `Python dependencies available`, the Python dependencies are installed.

> [!NOTE]
> If all checks in sections 2.1.1 through 2.1.4 pass and ub-device-manager is already installed, you can skip package installation. Otherwise, still install ub-device-manager as described in section 3. Still complete section 2.1.5 and verify the libvirtd and QEMU settings in steps 2 through 8 of [Installing Virtualization Components](#222-installing-virtualization-components).

#### 2.1.5 Loading and Checking Kernel Modules for UB Passthrough

1. Load the kernel modules related to UB passthrough:

    ```bash
    modprobe ubmempfd
    modprobe vfio-ub
    ```

2. Check whether the modules are loaded:

    ```bash
    lsmod | grep -E 'ubmempfd|vfio_ub'
    ```

### 2.2 Installing Dependencies

#### 2.2.1 Configuring the openEuler Software Repository

1. Edit the software repository configuration file:

    ```bash
    vi /etc/yum.repos.d/openEuler.repo
    ```

2. Add the following content:

    ```ini
    [openEuler-everything]
    name=openEuler-everything
    baseurl=http://repo.openeuler.org/openEuler-24.03-LTS-SP4/everything/aarch64/
    enabled=1
    gpgcheck=0

    [openEuler-EPOL]
    name=openEuler-epol
    baseurl=http://repo.openeuler.org/openEuler-24.03-LTS-SP4/EPOL/main/aarch64/
    enabled=1
    gpgcheck=0

    [openEuler-update]
    name=openEuler-update
    baseurl=http://repo.openeuler.org/openEuler-24.03-LTS-SP4/update/aarch64/
    enabled=1
    gpgcheck=0
    ```

3. After editing and saving the file, run the following commands to rebuild the software repository cache:

    ```bash
    dnf clean all
    dnf makecache
    ```

#### 2.2.2 Installing Virtualization Components

1. Run the following command to install the virtualization components libvirt and QEMU, python3-libvirt, and edk2-aarch64:

    ```bash
    dnf install -y  qemu* libvirt* python3-libvirt edk2-aarch64
    ```

2. Edit the libvirt configuration file:

    ```bash
    vi /etc/libvirt/libvirtd.conf
    ```

3. Configure authentication for the local Unix read/write socket and set up libvirtd logging. Setting `auth_unix_rw = "none"` disables authentication for this socket. If an entry already exists, uncomment and update it to avoid duplicates.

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

6. After saving, restart libvirtd to apply the configuration:

    ```bash
    systemctl restart libvirtd
    ```

    > **Required for regular VMs.** Add `<seclabel type="none"></seclabel>` as a direct child of `<domain>` in the base XML. Without this setting, QEMU may be denied access to the `ubmempfd` device node `/dev/ubmempfd`, preventing the VM from starting.

    The installation and passthrough examples use aarch64. Match the regular VM XML to the host. Use `virt` and `system-serial` on aarch64. On x86_64, use `q35` and `isa-serial` and omit `<gic>`. See section 2.2 of the [regular VM guide](./vm_basics.md) for firmware, image, and QEMU paths.

7. Verify basic functionality by running the following `virsh` command:

    ```bash
    virsh list --all
    ```

8. Check the libvirtd service status. If the status is `active (running)`, libvirtd has started successfully.

    ```bash
    systemctl status libvirtd
    ```

#### 2.2.3 Installing UBS Engine

To install UBS Engine and related dependencies, run the following commands:

```bash
export ENABLE_AI=true
dnf install -y ubs-engine
dnf install -y ubs-engine-client-libs python3-ubs-engine ipmitool
```

UBS Engine access authorization is configured after the ub-device-manager RPM is installed and the service account is created. See [Configuring UBS Engine Access Permissions](#33-configuring-ubs-engine-access-permissions).

#### 2.2.4 Installing Basic Tools

1. Run the following command to install tools related to dmidecode:

    ```bash
    dnf install -y sudo dmidecode
    ```

2. Run the following command to verify basic functionality:

    ```bash
    sudo dmidecode -t 131
    ```

3. Ensure that the command returns output and that, in the Header and Data fields of the output, the fifth byte is `00` rather than `FF`.

    Example output:

    ```output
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
    > - In the example output, the fifth byte of the Header and Data fields is `00`.
    > - In SMBIOS, the fifth byte of the Header and Data fields is the Flag field, which indicates whether the BMC obtained the data. `00` indicates success and `FF` indicates failure. The BMC must obtain the data successfully; otherwise, subsequent NPU passthrough VM workflows are affected.

#### 2.2.5 Installing Python Dependencies (Optional)

The ub-device-manager RPM declares the Python runtime dependencies through `Requires`. When installing the RPM with `dnf install` or `yum install`, the package manager automatically installs the required dependencies; no manual pip installation is needed.

If you install with `rpm -ivh`, ensure that the following prerequisites are installed first; otherwise installation fails because of missing dependencies:

```bash
dnf install -y \
  python3 \
  python3-fastapi \
  python3-uvicorn \
  python3-pydantic \
  python3-httpx \
  python3-typer \
  python3-rich \
  python3-pyyaml \
  python3-defusedxml \
  sudo \
  dmidecode
```

Run the following command to verify the Python dependencies:

```bash
python3.11 -c \
"import fastapi, uvicorn, pydantic, httpx, typer, rich, yaml, defusedxml; print('Python dependencies available')"
```

If the output contains `Python dependencies available`, the dependencies are installed.

## 3. Installing the Software Package

### 3.1 Installing the RPM

1. Go to the directory that contains the ub-device-manager RPM package and view the package to be installed:

    ```bash
    ls -lh ub-device-manager-*.aarch64.rpm
    ```

2. Ensure that the matched file is the target version to install, and then use either of the following methods:

    Method 1 (recommended): Install with dnf/yum, which automatically resolves and installs the dependencies declared in `Requires`:

    ```bash
    dnf install -y ./ub-device-manager-*.aarch64.rpm
    ```

    You can also use:

    ```bash
    yum install -y ./ub-device-manager-*.aarch64.rpm
    ```

    Method 2: If all prerequisites have been installed as described in section 2.2.5, install with rpm:

    ```bash
    rpm -ivh ub-device-manager-*.aarch64.rpm
    ```

    > [!NOTE]
    > `rpm -ivh` does not install dependencies automatically. If `python3`, `sudo`, `dmidecode`, or any Python dependency package declared in `Requires` is missing, the installation fails. Install the prerequisites in section 2.2.5 first, or use the dnf/yum method above.

3. Check the installation result:

    ```bash
    rpm -q ub-device-manager
    ```

4. Confirm that the Python runtime dependencies are available:

    ```bash
    python3.11 -c \
    "import fastapi, uvicorn, pydantic, httpx, typer, rich, yaml, defusedxml; print('Python dependencies available')"
    ```

5. The installation process performs the following operations:

   - Creates the service account and user group `ub-device-manager`.
   - Installs the server, CLI, and Python SDK.
   - Installs the configuration file, systemd service file, and SMBIOS read authorization file.
   - Enables the service to start on boot, but does not start the service immediately.

### 3.2 Installation Paths

| Content | Path |
| --- | --- |
| Server, CLI, and SDK code | `/usr/lib/python3.11/site-packages/ub_device_manager/` |
| CLI entry point | `/usr/bin/ubdmctl` |
| Configuration file | `/etc/ub_device_manager/ub_device_manager.toml` |
| systemd service file | `/etc/systemd/system/ub-device-manager.service` |
| SMBIOS read authorization | `/etc/sudoers.d/ub-device-manager-smbios` |
| Log directory | `/var/log/ub_device_manager/` |

After installation, adjust the configuration as needed by referring to the [Configuration File](./configuration.md), and complete the following access authorization before starting the service.

### 3.3 Configuring UBS Engine Access Permissions

The following steps are performed after the ub-device-manager RPM is installed. Even if the dependencies are already installed and you skip [Installing Dependencies](#22-installing-dependencies), you must still check the authorization configuration in this section.

1. Add the `ub-device-manager` service account to the `ubse` group:

    ```bash
    usermod -aG ubse ub-device-manager
    id ub-device-manager
    ```

2. Edit the UBS Engine permission configuration file:

    ```bash
    vi /etc/ubse/ubse_auth_default.conf
    ```

3. Add the following content to the existing `[auth.user.default]` configuration section. If the user already exists, you must check and modify the original configuration to avoid adding a duplicate entry:

    ```ini
    ub-device-manager = default_op
    ```

4. Retain the original configurations of other users. After ongoing UBS Engine operations are complete, restart the service to apply the authorization:

    ```bash
    systemctl restart ubse
    systemctl status ubse --no-pager
    ```

5. Confirm that the status is `active (running)`, and then start or restart ub-device-manager so that the service process uses the updated group permissions.

## 4. Starting and Verifying

### 4.1 Starting the Service

After confirming that the dependent services and access permissions are configured, start ub-device-manager:

```bash
systemctl daemon-reload
systemctl restart ub-device-manager
```

### 4.2 Checking Service Status

```bash
systemctl status ub-device-manager --no-pager
```

> [!NOTE]
> If the status is `active (running)`, the service process is running.

### 4.3 Verifying the NPU Query Function

```bash
ubdmctl npu list
```

Example output:

```text
✔ Execution successful.
┏━━━━━┳━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━┳━━━━━━━━━━┓
┃ id  ┃ guid                                  ┃ bus_guid ┃
┡━━━━━╇━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━╇━━━━━━━━━━┩
│ 1-1 │ cc08-a002-0-2-000000-000000e70e940189 │          │
│ 1-2 │ cc08-a002-0-2-000000-000000e70e94018a │          │
│ 1-3 │ cc08-a002-0-2-000000-000000e70e94018b │          │
│ 1-4 │ cc08-a002-0-2-000000-000000e70e94018c │          │
│ 1-5 │ cc08-a002-0-2-000000-000000e70e940089 │          │
│ 1-6 │ cc08-a002-0-2-000000-000000e70e94008a │          │
│ 1-7 │ cc08-a002-0-2-000000-000000e70e94008b │          │
│ 1-8 │ cc08-a002-0-2-000000-000000e70e94008c │          │
└─────┴───────────────────────────────────────┴──────────┘
```

The actual device IDs, GUIDs, and binding states depend on the query results in the current environment.

## 5. Upgrading

This document uses the approach of uninstalling the old version and then installing the new version.

Before upgrading, ensure that ongoing virtual machine (VM) creation, deletion, and device operations are complete, and back up the configuration and logs as needed.

### 5.1 Uninstalling the Old Version

```bash
rpm -e ub-device-manager
```

### 5.2 Installing the New Version

Go to the directory that contains the new-version RPM package, confirm that the matched file in the directory is the target version, and then run the following command:

```bash
dnf install -y ./ub-device-manager-*.aarch64.rpm
```

If all prerequisites required by the new version have been installed, you can also use:

```bash
rpm -ivh ub-device-manager-*.aarch64.rpm
```

Check the installed version:

```bash
rpm -q ub-device-manager
```

### 5.3 Checking the Configuration and Starting

Check the dependencies, configuration, and access permissions against the requirements of the new version, and then run the following command:

```bash
systemctl daemon-reload
systemctl start ub-device-manager
systemctl status ub-device-manager --no-pager
```

Verify the NPU query function:

```bash
ubdmctl npu list
```

## 6. Uninstalling

### 6.1 Preparations Before Uninstallation

Before uninstallation, wait for ongoing operations to complete and back up the configuration and logs as needed.

Uninstalling the software package does not automatically delete VMs, VM disks, or release bound UB devices. If these business resources are no longer in use, you must complete their deletion and unbinding through ub-device-manager before uninstallation to avoid tying up resources in the long term.

Undefining an NPU passthrough VM only through `virsh` does not call UBS Engine to release its device bindings. You must complete VM deletion and the related device unbinding through the ub-device-manager VM deletion process. If the VM has already been undefined by other means, you must unbind the devices separately.

### 6.2 Uninstalling the Software Package

```bash
rpm -e ub-device-manager
```

### 6.3 Checking the Uninstallation Result

```bash
rpm -q ub-device-manager
```

> [!NOTE]
> After a successful uninstallation, a message indicates that the software package is not installed.
