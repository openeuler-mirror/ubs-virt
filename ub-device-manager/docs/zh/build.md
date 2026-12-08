# ub-device-manager构建指导

## 1. 构建说明

本文介绍ub-device-manager的构建依赖、构建方法和构建产物。

ub-device-manager基于Python实现，构建过程将服务端、Python SDK、CLI和相关配置文件打包为RPM。

> [!NOTE] 说明
> 本文安装构建依赖的命令默认使用root用户执行。

当前默认构建的软件包使用Python 3.11的安装路径和启动命令。构建过程不安装Python运行依赖，也不验证libvirt、UBS Engine（UB Service Core Engine）或NPU驱动是否可用；具体运行环境准备参见[安装部署指导](./install.md)。

| 项目 | 要求 |
| --- | --- |
| 操作系统 | openEuler 24.03 LTS SP4 |
| CPU架构 | aarch64 |
| 源码位置 | ubs-virt仓库中的 `ub-device-manager` 目录 |

## 2. 构建依赖

安装构建依赖：

```bash
dnf install -y rpm-build tar gzip git
```

## 3. 构建方法

### 3.1 获取源码

拉取开源ubs-virt项目的 `master` 分支，并进入ub-device-manager源码目录：

```bash
git clone -b master https://atomgit.com/openeuler/ubs-virt.git
cd ubs-virt/ub-device-manager
```

主要构建文件如下所示：

| 文件或目录 | 说明 |
| --- | --- |
| `build_rpm.sh` | RPM构建入口 |
| `ub_device_manager.spec` | 定义软件包信息、安装路径和安装脚本 |

### 3.2 执行构建

在 `ub-device-manager` 目录执行：

> [!NOTE] 说明
> 每次构建会清理 `output/` 目录中已有的 `ub-device-manager-*.rpm`文件。如需保留历史产物时，请在构建前进行备份。

```bash
bash build_rpm.sh
```

构建成功后，终端会显示类似信息：

```text
==== Build finished, RPM located at: ....../ubs-virt/ub-device-manager/output ====
```

## 4. 构建产物

构建完成后，从 `output/` 目录获取用于安装和部署的RPM软件包：

| 路径 | 产物                                      | 用途 |
| --- |-----------------------------------------| --- |
| `output/` | `ub-device-manager-*.aarch64.rpm` | 用于安装和部署 |

查看生成的软件包：

```bash
ls -lh output/ub-device-manager-*.aarch64.rpm
```

RPM安装、服务授权与启动步骤见[安装部署指导](./install.md)。
