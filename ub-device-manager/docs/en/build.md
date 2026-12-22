# ub-device-manager Build Guide

## 1. Build Description

This document describes the build dependencies, build procedure, and build output of ub-device-manager.

ub-device-manager is implemented in Python. The build process packages the server, Python SDK, CLI, and related configuration files into an RPM.

> [!NOTE]
> The commands for installing build dependencies in this document are executed as the root user by default.

The package built by default uses the Python 3.11 installation paths and startup commands. The build process does not install Python runtime dependencies or verify that libvirt, UBS Engine, or NPU drivers are available. For environment preparation, see the [Installation and Deployment Guide](install.md).

| Item | Requirement |
| --- | --- |
| Operating system | openEuler 24.03 LTS SP4 |
| CPU architecture | aarch64 |
| Source location | The `ub-device-manager` directory in the ubs-virt repository |

## 2. Build Dependencies

Install the build dependencies:

```bash
dnf install -y rpm-build tar gzip git
```

## 3. Build Procedure

### 3.1 Obtaining the Source Code

Clone the `master` branch of the open-source ubs-virt project and go to the ub-device-manager source directory:

```bash
git clone -b master https://atomgit.com/openeuler/ubs-virt.git
cd ubs-virt/ub-device-manager
```

The main build files are as follows:

| File or directory | Description |
| --- | --- |
| `build_rpm.sh` | RPM build entry point |
| `ub_device_manager.spec` | Defines the package information, installation paths, and installation scripts |

### 3.2 Building

Run the following command in the `ub-device-manager` directory:

> [!NOTE]
> Each build removes existing `ub-device-manager-*.rpm` files from the `output/` directory. Back up any existing files before building if you need to retain them.

```bash
bash build_rpm.sh
```

After a successful build, the terminal displays information similar to the following:

```output
==== Build finished, RPM located at: ....../ubs-virt/ub-device-manager/output ====
```

## 4. Build Output

After the build, obtain the RPM package for installation and deployment from the `output/` directory:

| Path | Output | Purpose |
| --- | --- | --- |
| `output/` | `ub-device-manager-*.aarch64.rpm` | Installation and deployment |

View the generated package:

```bash
ls -lh output/ub-device-manager-*.aarch64.rpm
```

For RPM installation, service authorization, and startup procedures, see the [Installation and Deployment Guide](./install.md).
