# ubs-virt

<p> English | <a href="README.md">简体中文</a> </p>

> This project is open-sourced for the openEuler community. openEuler official website: <https://www.openeuler.org/>, official docs portal: <https://docs.openeuler.org/zh/>, UB software stack docs: <https://docs.openeuler.org/zh/docs/24.03_LTS_SP3/unifiedbus/unifiedbus/introduction/introduction.html>

## Overview

ubs-virt provides components for soft partitioning of NPU compute resources, tuning VM linearity, optimizing large model inference in VMs with NPU passthrough, and managing UB devices. Currently only the aarch64 architecture is supported for both build and runtime.

## Components

1. ubs-virt-enpu: ubs-virt-enpu enables NPU compute capability allocation, supporting configurable allocation of compute capability and graphics memory resources (delivered separately, not included in RPM packaging).
2. virt-awaresched: virt-awaresched optimizes virtualization scheduling, reducing the performance overhead of unnecessary vCPU migration and improving the linearity of VMs.
3. virt-optimizer: virt-optimizer provides NPU passthrough VM large model inference performance bottleneck analysis and performance optimization suggestions.
4. ub-device-manager lets users query, bind, and unbind NPUs and create and delete VMs with NPU passthrough. It also supports passthrough of the associated Hi1825 smart NICs.

## Instruction

1. ubs-virt-enpu: [ubs-virt-enpu Instruction](./ubs-virt-enpu/README.md)
2. virt-awaresched: [virt-awaresched Instruction](./virt-awaresched/README.md)
3. virt-optimizer: [virt-optimizer Instruction](./virt-optimizer/README.md)
4. [ub-device-manager Quick Start](./ub-device-manager/docs/en/quick_start.md)

## Component Documents

See [docs/zh](./docs/zh) for virt-awaresched and virt-optimizer documentation and [ub-device-manager/docs/en](./ub-device-manager/docs/en) for ub-device-manager documentation.

## Build and Install

### Build dependencies

```bash
yum install gcc gcc-c++ cmake make patch systemd \
    libvirt-devel libboundscheck \
    clang libbpf-devel bpftool rapidjson-devel
```

### Build

```bash
# virt-awaresched (artifacts in virt-awaresched/build/bin/)
cd virt-awaresched && bash build.sh && cd ..

# virt-optimizer (artifacts in virt-optimizer/build/release/)
cd virt-optimizer && bash build.sh && cd ..
```

### RPM packaging

```bash
# Option 1: repository-wide spec (for the release repository ubs-virt.spec, currently packaging virt-awaresched)
rpmbuild -bb ubs-virt.spec

# Option 2: local per-component packaging
(cd virt-awaresched && bash build.sh package)
(cd virt-optimizer && bash build.sh)
```

ub-device-manager uses a separate script to build its RPM. See the [ub-device-manager build guide](./ub-device-manager/docs/en/build.md) for dependencies and packaging steps.

The RPM layout of virt-awaresched complies with the openEuler packaging policy: executables under `/usr/bin`, systemd unit under `/usr/lib/systemd/system`.

## Directory Layout

```text
ubs-virt
├── docs               # Component overview and per-component user documents
├── virt-awaresched    # VM aware scheduling service (src sources and test cases)
├── virt-optimizer     # Performance bottleneck analysis and tuning tool (ebpf/src sources and ebpf/tests test cases)
├── ubs-virt-enpu      # NPU compute partitioning service (delivered separately)
└── ub-device-manager  # UB device management service, ubdmctl CLI, and Python SDK
```

## Architecture

Components are deployed independently of each other:

- virt-awaresched: the vas-daemon service listens to VM events via libvirt to perform vCPU pinning and CPU compaction; vasctl is the CLI tool communicating with vas-daemon over socket.
- virt-optimizer: collects VM performance data via eBPF, analyzes inference performance bottlenecks of NPU passthrough VMs and provides tuning suggestions.
- ubs-virt-enpu: NPU compute partitioning service (delivered separately).
- ub-device-manager uses UBS Engine to allocate and release UB devices, adds passthrough settings to the base XML, and manages VMs through libvirt. The `ubdmctl` CLI and Python SDK access the service's HTTP API over a Unix domain socket.

See [ARCHITECTURE.md](./docs/virt_awaresched/design/ARCHITECTURE.md)。 for the detailed design of virt-awaresched.

## Contributing

Refer to [CONTRIBUTING.md](./docs/virt_awaresched/contributing/CONTRIBUTING.md) for environment setup, coding style and UT guidelines.

Run unit tests:

```bash
cd virt-awaresched && bash build.sh test
```

## License

This project is licensed under [Mulan PSL v2](./LICENSE).
