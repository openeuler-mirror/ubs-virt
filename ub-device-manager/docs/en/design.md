# ub-device-manager Design Description

This document describes the overall architecture of ub-device-manager, framework selection, external interface implementation, UB Service Core Engine (UBS Engine) calls, and the process of converting device return values into virtual machine (VM) XML, so that developers and maintainers can understand the current implementation.

This document focuses on the NPU in the current source code and its associated Hi1825 NIC passthrough flow. Although the service has registered an SSU application, SSU-related features are still under development, so they are not discussed in this document. For the NPU passthrough procedures, see [Quick Start](./quick_start.md). For the method of manually filling in XML, see [NPU Passthrough VM XML Configuration Guide](./npu_passthrough_xml.md).

## 1. Design Objectives

The component receives the base VM XML prepared by the user, connects device selection, UBS Engine allocation, passthrough XML generation, and libvirt VM management, and provides unified entry points for query, bind, create, and delete operations.

| Participant | Responsibility |
| --- | --- |
| Caller | Provides the base XML, UPI, and device requirements; prepares resources such as CPU, memory, disks, firmware, networking, and hugepages. |
| ub-device-manager | Validates requests, selects devices, orchestrates external calls, generates UnifiedBus (UB) and Type 131 configurations, and handles exceptions. |
| UBS Engine | Provides host UB device information, allocates and binds devices, provides bus instances and devices, and releases bindings. |
| libvirt | Receives complete XML and defines, starts, queries, and deletes VMs. |
| Associated QEMU and kernel drivers | Implement UB, UMMU, device mapping, and VM running capabilities. |

## 2. Overall Architecture and Frameworks

### 2.1 Frameworks and Purposes

| Framework or Mechanism | Current Purpose |
| --- | --- |
| Python 3.11, `asyncio` | Organizes asynchronous requests and tasks; uses `asyncio.to_thread` to call synchronous UBS Engine, libvirt, and SMBIOS read logic. |
| FastAPI, Uvicorn | Defines HTTP routes and runs the ASGI service, receiving requests through a local Unix domain socket. |
| Pydantic | Defines request, response, and internal data models and validates types, enumerations, and field formats. Cross-field and device state validation is supplemented by the business layer. |
| Custom `AsyncTaskChain` | Splits an operation into sequentially executed tasks, shares request context, and supports named locks and exception handling. |
| HTTPX | Synchronous HTTP client for the SDK and CLI, accessing the service through UDS. |
| Typer, Rich, PyYAML | Generates the CLI based on the local OpenAPI contract, parses command parameters, and displays tables, tree results, and error information. |
| defusedxml, ElementTree | The former parses and checks input XML, and the latter builds and serializes output XML. |
| logging, ContextVar | Writes logs and passes request IDs and task context in asynchronous requests. |
| systemd, TOML | Manages service processes and running parameters. |

> [!NOTE]
> `AsyncTaskChain` runs within the current HTTP request, and the interface waits for the task to complete before returning a result. It is not a background task queue, so it does not generate a task ID for later polling and cannot persist task state.

### 2.2 Module Responsibilities

| Module | Main Responsibility |
| --- | --- |
| `run.py` | Initializes logs and UDS, starts Uvicorn, and sets socket permissions. |
| `common/factory.py` | Merges VM, NPU, and SSU routes and registers middleware for request IDs, elapsed time, and exception handling. |
| `app/` | Declares interface models and routes and assembles corresponding task chains. |
| `domain/npu/` | Converts device inventory, reads FE and host topology, performs affinity filtering, and allocates and releases devices through UBS Engine. |
| `domain/vm/` | Reads base XML, parses memory NUMA binding, converts UB configurations, parses Type 131, and calls libvirt. |
| `common/async_task_framework.py` | Manages task lifecycle, request context, named locks, and exit cleanup. |
| `ub_dm_sdk/` | Provides Python call functions, client models, and a UDS HTTP client. |
| `ub_device_manager_cli.py`, `openapi.yaml` | Dynamically generates commands and converts command parameters into HTTP requests. |

## 3. Implementation of HTTP, SDK, and CLI

### 3.1 HTTP Service

`run.py` mounts `common.factory:final_app` on Uvicorn and listens on `/var/run/ub_device_manager/ub_device_manager.sock`. The current service entry point is not configured to listen on TCP; the host name in the HTTP client is only a logical address, and the connection is actually established through UDS.

`factory.py` uses `new_app.router.routes.extend(...)` to merge the routes of each business application. The main NPU and VM interfaces are as follows:

| HTTP Interface | Business Entry Point | Result |
| --- | --- | --- |
| `GET /npu` | `QueryNpuTask` | NPU device list. |
| `POST /npu/bind` | `BindNpuDeviceTask` | `bus_guid`, `tid`, `uba`, `size`, and the device list. |
| `POST /npu/unbind` | `UnbindNpuDeviceTask` | Unbind completion message. |
| `POST /vm/create` | XML preparation, device binding, XML build, and startup task chain. | Creation completion message. |
| `DELETE /vm/{name}` | VM deletion and device unbinding task chain. | Deletion completion message. |

FastAPI validates requests using the server-side `app/models.py`. The task layer further validates the choice between the two XML inputs, the mutual exclusivity of device IDs and counts, duplicate IDs, allowed counts, and whether devices are idle. Currently, the supported NPU counts are 1, 2, 4, and 8, and the UPI range is `0x0001` to `0x0fff`.

The response model determines the JSON structure of successful responses. Exception handlers convert Pydantic validation errors into 422, business `HTTPException`s into corresponding status codes, and other unhandled exceptions into 500. Currently, the exception response body is a JSON string and is not uniformly wrapped into a `{code, msg}` object. The response headers include `X-Request-ID` and `X-Process-Time`, which are used to correlate logs and to measure processing time.

### 3.2 Python SDK

The SDK calls the service through HTTPX and UDS and does not directly access UBS Engine or libvirt. Wrapper functions prepare the request model with `model_dump(exclude_none=True)`, and `UbDeviceManagerClient` sends the HTTP request, calls `raise_for_status()`, and parses the response, after which the wrapper function assembles the return value. A client is created and closed for each request, with `trust_env=False` set. The UDS path is taken in order from an explicit parameter, `UBDM_UDS_PATH`, and the default path. The default timeout is 10 seconds and can be increased for time-consuming operations.

| SDK Function | HTTP Interface | Return Value |
| --- | --- | --- |
| `get_host_npu_device()` | `GET /npu` | `NpuDeviceInfo` list. |
| `bind_npu_device()` | `POST /npu/bind` | `(tid, uba, size, bus_guid, devices)`. |
| `unbind_npu_device()` | `POST /npu/unbind` | No business data. |
| `create_vm()`, `delete_vm()` | `POST /vm/create`, `DELETE /vm/{name}` | Server-side result dictionary. |

The SDK and the server define request models separately, and the server still needs to perform independent validation.

### 3.3 CLI

The CLI reads `openapi.yaml` in the program directory, parses it with the YAML SafeLoader, and resolves schema references, HTTP methods, path parameters, request body attributes, types, and required fields.

The generation rules are as follows:

| OpenAPI Content | CLI Representation |
| --- | --- |
| The first path segment, such as `/npu` or `/vm` | Typer command groups `npu` and `vm`. |
| `GET /npu` | `ubdmctl npu list`. |
| `POST /npu/bind`, `POST /vm/create` | `ubdmctl npu bind`, `ubdmctl vm create`. |
| `DELETE /vm/{name}` | `ubdmctl vm delete NAME`, with the path field as a positional argument. |
| Request body and query fields | `--<field name>` options, for example `--npu_ids`. |

`build_executor()` uses `inspect.Signature` to generate function signatures that Typer can recognize. Raw options are first received as strings and then converted into integers, booleans, lists, or objects according to the contract; path values are filled into the URL, query values are placed in query parameters, and request body fields form the JSON. Unrecognized extra parameters are rejected.

The CLI accesses the service directly through HTTPX and does not call Python SDK functions. The current timeout is 20 minutes. The response logic is as follows: a successful response is displayed as a Rich table or tree according to the data shape; on failure, the HTTP status and error content are displayed and the process exits with a non-zero exit code. `--verbose` displays request parameters and more detailed error information.

The CLI uses the static OpenAPI file provided with the package and does not automatically fetch the contract from the server at startup. Therefore, when adding interfaces or modifying fields, you must maintain the server models, `openapi.yaml`, the SDK, and the corresponding tests in sync to avoid inconsistencies between the client and the server.

## 4. UBS Engine Interfaces and Formation of Binding Results

### 4.1 Call Wrappers

`NpuClient` wraps the synchronous interfaces in `ubse.ubs_engine_npu` and calls them in threads using `asyncio.to_thread`, so that synchronous external operations do not directly block the ASGI event loop. The following are the call forms currently used by UBDM and do not represent all the capabilities of the UBS Engine interfaces:

| UBS Engine Interface | Currently Passed Parameters | Currently Received Result and Purpose |
| --- | --- | --- |
| `get_host_ub_devices()` | None. | A list of device inventory objects, used for query, selection, and locating devices before unbinding. |
| `alloc_devices(...)` | `upi`, `bus_guid`, `device_list`. | Received as `bus_guid, _`, using the first return value as the bus instance GUID for this operation; the second return value is currently unused. |
| `query_uba_tid_size(...)` | `bus_instance_guid=bus_guid`. | Receives `(tid, uba, size)`, used to generate `ubmem_vmmu` parameters. |
| `free_devices(...)` | `bus_instance_guid`, `device_list`. | Does not use the business return value; exceptions are propagated upward. The function is used for unbinding and failure compensation. |

During initialization, `NpuClient` also registers a process-level UBS Engine log callback, but the current callback does not forward log content. UBDM records operation logs in its own calls and in the business layer.

### 4.2 Inventory Fields and Device Selection

The inventory query result is first converted into the internal `UbDeviceInfo`:

| UBS Engine Inventory Field | UBDM Field | Purpose |
| --- | --- | --- |
| `device_id` | `id` | Used for user device selection and for constructing allocation and release requests. |
| `device_type` | `type` | Distinguishes NPU, NIC_PFE, and NIC_VFE. |
| `guid` | `guid` | Device GUID in the subsequent hostdev XML. |
| `bus_instance` | `bus_guid` | Determines whether a device is bound, or locates devices to be released by bus instance. |
| `affinity_devs` | `affinity_devs` | Finds the paired NIC_VFE and the P_IDEV used to determine NUMA affinity. |

The adapter layer retains the NPU, NIC_PFE, and NIC_VFE inventory, and `GET /npu` returns only the NPUs among them. The selector builds an index with `(type, id)` to avoid confusing devices of different types based on ID alone.

When an ID is specified, the target NPU is checked to exist and to have an empty `bus_guid`. When a count is specified and no affinity policy is passed, the first few idle NPUs are selected in inventory traversal order. When `need_nic=True`, only NPUs with an available paired NIC_VFE are selected, and the NIC_VFE is appended to the device list; the NIC_PFE is not treated as a NIC passthrough object.

Associated NIC linking and memory affinity selection are two separate rules: the former finds the NIC_VFE from `affinity_devs`, and the latter uses the P_IDEV therein to locate the host NUMA corresponding to the NPU.

#### Memory and NPU Affinity Selection

**Interface Parameters**

- The `affinity_policy` of `POST /vm/create` is only used for automatic card selection with `npu_count`.
- When it is passed together with `npu_ids`, or when `npu_count` is not provided, 400 is returned before the XML is read and devices are queried.
- When omitted or set to `null`, the original card selection behavior is retained. `POST /npu/bind` does not accept this parameter.

**Memory Configuration Validation**

- When the policy is enabled, `VmMemoryAffinityParser` requires all base memory to use hugepages and to be explicitly bound to a host NUMA node.
- `placement` and `mode` are validated as `static` and `strict`, respectively, and omitted attributes are also parsed with these two values.
- `<devices><memory>` additional memory devices are not within the scope of the current parser, and 400 is returned when the policy is enabled.

**VM NUMA Memory Binding Policy**

For each VM NUMA node, its `numatune/memnode` takes precedence; otherwise, the general `numatune/memory` is used. The host NUMA node IDs actually used are deduplicated into the set **`N`**. Each memory cell can be bound to multiple host NUMA nodes, and crossing sockets is allowed.

**HostTopologyProvider Topology Discovery Mechanism**

`HostTopologyProvider` obtains `P_IDEV.device_id` (the UB FE ID) from the `affinity_devs` of each NPU in this UBS Engine inventory, reads `/sys/bus/ub/devices/{FE ID}/numa`, and converts hexadecimal values such as `0x03` into host NUMA node IDs. It then determines the socket to which the NUMA belongs based on `/sys/devices/system/cpu/cpu*/node*` and `topology/physical_package_id`.

**FE ID Identification and Passthrough Device Handling Rules**

The FE ID retains the original string and is not inferred from the NPU ID or GUID. A passthrough Virtual Function Entity (VFE) inherits the FE affinity relationship, and the GUID of the device to be passed through is still used when XML is generated. The service account must be able to read the preceding sysfs files and traverse their directories.

**Inventory Validation**

The current implementation checks all NPUs in the inventory, including bound devices:

- Each must have exactly one `P_IDEV` whose NUMA must be readable and correspond to a valid host node; otherwise, 503 is returned before allocation.
- When the socket cannot be determined, it is recorded as unknown, and the `socket` policy fails selection when the socket of a memory node is unknown.
- Topology comes from real-time UBS Engine queries and sysfs, with no need for `npu-smi`, fixed topology files, or a database.

The known socket IDs of the host NUMA nodes in `N` are deduplicated into the set **`S`**. The affinity NUMA of each candidate NPU comes from its FE, and the affinity socket comes from that NUMA. Bound NPUs are excluded before selection; when `need_nic=True`, NPUs without an idle paired NIC_VFE are also excluded.

**Policy Selection Rules**

| Policy | Selection Rule |
| --- | --- |
| `required` | Selects only NPUs whose affinity NUMA belongs to `N`. |
| `socket` | Selects only NPUs whose affinity socket belongs to `S`. |
| `preferred` | First selects NPUs whose affinity socket belongs to `S`, and fills the shortfall with other idle NPUs; NPUs whose affinity NUMA belongs to `N` are not given additional priority. |

**Sorting and Exception Handling**

- Within each priority level, selection is performed in **ascending string order** of device IDs.
- If there are not enough matching devices, 545 is returned, and a balanced number of NPUs across NUMA nodes or sockets is not guaranteed.
- Whether the host NUMA node referenced by the XML memory binding exists is also validated during card selection; if it does not exist, 545 is currently returned, and the host NUMA node ID in the XML must be corrected.
- An affinity policy is not accepted when `npu_ids` is specified, and devices and paired NICs are still checked according to the original flow.

**Configuration Example**

For an XML configuration example, see [CLI User Guide](cli_userguide.md#optional-memory-affinity-policy).

### 4.3 From Allocation Requests to Binding Results

After devices are selected, UBDM constructs `device_list` with their `device_id` and `device_type`. When calling UBS Engine, it removes the `0x` prefix of the UPI and creates a new bus instance with an empty `bus_guid`. The fields of the binding result come from the following interfaces:

| Source | Result Field |
| --- | --- |
| `get_host_ub_devices()` | The type, ID, and GUID of the selected devices. |
| `alloc_devices()` | `bus_guid`. |
| `query_uba_tid_size()` | `tid`, `uba`, and `size`. |

These fields are combined into `BindNpuDeviceResult` for XML construction and exception compensation.

## 5. How Binding Results Are Converted into XML

> **Required for regular VMs.** Add `<seclabel type="none"></seclabel>` as a direct child of `<domain>` in the base XML. Without this setting, QEMU may be denied access to the `ubmempfd` device node `/dev/ubmempfd`, preventing the VM from starting.

Match the regular VM XML to the host. Use `virt` and `system-serial` on aarch64. On x86_64, use `q35` and `isa-serial` and omit `<gic>`. See section 2.2 of the [regular VM guide](./vm_basics.md) for firmware, image, and QEMU paths.

`VmXmlBuilder` uses the user's base XML, `BindNpuDeviceResult`, and the host `SmbiosType131` to generate the final domain XML. The user's existing regular VM configuration is retained as the base, and the component adds UB passthrough and server type information.

### 5.1 Conversion Rules

| Input or Generation Rule | XML Location | Handling Method |
| --- | --- | --- |
| XML namespace constant | `qemu:commandline` | Uses the `http://libvirt.org/schemas/domain/qemu/1.0` namespace. |
| Fixed identifier `1` | `<iommufds>1</iommufds>` | Provides a consistent IOMMUFD reference for the UB hostdev; other non-empty identifier values are currently rejected. |
| `bus_guid` | `devices/controller/source/businstance/@guid` | Uses the original bus instance GUID. |
| `bus_guid`-derived value | UB controller's `address/@guid` | Split by `-`, change the fourth segment to `2`, and leave the other segments unchanged. |
| `len(devices)` | UB controller's `ports/@num` | Includes all devices to be passed through; the paired NIC_VFE is also counted in the port number. |
| Fixed configuration | UB controller | `type='ub'`, `index='0'`, child element `<model name='ubc'/>`, and address `eid='0x1'`. |
| Each `devices[i].guid` | The source address and UB address of the hostdev | Writes the device GUID in both places, with driver `vfio`, `managed='yes'`, and `iommufd='1'`. |
| Device order `i`, starting from 0 | hostdev address, port, and alias | `eid=hex(i+2)`, `tport=str(i)`, `teid='0x1'`, port `index='0'`, and alias `ub-i`. |
| Fixed model | `devices/iommu` | Adds `<iommu model='ummu'/>`; reuses the model if it already exists. |
| `tid`, `uba`, `size` | `qemu:commandline` | Generates two parameters: `-device` and `ubmem_vmmu,tid=...,uba=...,size=...`. |
| Host Type 131 parsing result | `sysinfo/type131/entry` | Converts values into decimal strings and writes server networking information. |
| SMBIOS usage mode | `os/smbios/@mode` | Set to `sysinfo` so that the associated virtualization components use the provided information. |

The IOMMUFD identifier `1` and the `tid` returned by UBS Engine belong to different configurations and cannot replace each other. Device IDs are used for query and allocation, and device GUIDs are used in XML. The original bus GUID is used for the binding relationship and release, while the derived address GUID of the controller cannot be used to unbind.

For a complete XML example, see [NPU Passthrough VM XML Configuration Guide](./npu_passthrough_xml.md).

### 5.2 Source of Type 131

`PrepareVmSmbiosTask` calls `VmSmbios` before UBS Engine allocation to read the host SMBIOS Type 131 once with `/usr/bin/sudo -n /usr/sbin/dmidecode -t 131 -u`, with a timeout of 60 seconds and no retry. Type 131 is used to pass server networking information to the VM, and the parsing result is placed in the task context of this request.

The parser checks the record type, length, and `Flag=0`. The offsets in the following table are measured from the first byte of `Header and Data`, multi-byte fields are read in little-endian order, and XML values are written as decimal strings.

| Offset | Host Field | XML Attribute |
| --- | --- | --- |
| `04h` | Flag | `flag` |
| `05h` to `06h` | PodId | `pod_id` |
| `07h` | SlotId | `slot_id` |
| `08h` | Mesh_Type | `mesh_type` |
| `09h` to `0Ch` | SuperPodId | `super_pod_id` |
| `0Dh` to `0Eh` | ServedIndex | `served_index` |

`type_name` is fixed at `UB INFO`. `VmXmlBuilder` writes these attributes into `sysinfo/type131/entry` and sets `os/smbios/@mode` to `sysinfo`. If SMBIOS `sysinfo` already exists, other entries are retained and only Type 131 is updated. The guest must still read Type 131 to verify the result.

## 6. Creation Flow and Exception Compensation

### 6.1 Normal Creation

```mermaid
flowchart TD
    A[PrepareVmXmlTask] --> B[PrepareVmSmbiosTask]
    B --> C[Acquire the device binding lock]
    C --> D[BindNpuDeviceTask]
    D --> E[Release the device binding lock]
    E --> F[BuildAndStartVmTask]
```

`PrepareVmXmlTask` validates the request and the size of the base XML and the `domain` root node, and rejects inputs that already contain a UB controller, UB hostdev, or `ubmem_vmmu`. When the affinity policy is enabled, it also parses hugepages and memory binding. When NPUs are requested, Type 131 is read first, and then the inventory is queried, devices are selected, and UBS Engine is called within the binding lock. After the lock is released, the passthrough XML is generated, and `VMClient` defines and starts the VM through the local `qemu:///system`. The user's original CPU and memory binding are retained when the XML is generated.

When no NPU is requested, Type 131 reading and device binding are skipped, and a regular VM is created from the base XML.

### 6.2 Task Context and Locks

The task chain uses a separate `Context` to pass the base XML, memory binding, Type 131, and binding result. When a task ends, locks that have not been explicitly released are released and the context is restored.

The creation route holds the `vm_bind_npu_device` lock only during inventory query, card selection, and binding. This lock takes effect only within the current process and is not used by the separate `/npu/bind` route, so it cannot serve as a global mutual exclusion guarantee for all resource operations.

### 6.3 Failure Handling

| Failure Stage | Current Handling |
| --- | --- |
| Input parameter, XML structure, or memory binding format validation failure | Returns 400; a parameter type or enumeration validation failure returns 422, and no device has been allocated. |
| Type 131 read or parsing failure | `PrepareVmSmbiosTask` returns 543; no device has been allocated, so no unbinding is needed. |
| Affinity topology read or device selection failure | A topology read failure returns 503; card selection errors such as insufficient idle NPUs matching the policy or a host NUMA node referenced by XML memory binding not existing return 545, and no device has been allocated. |
| `alloc_devices()` throws an exception | The exception is propagated upward; UBDM does not perform additional inventory verification or release in this branch. |
| Allocation succeeds but `query_uba_tid_size()` fails | `NpuClient.bind_devices()` calls `free_devices()` with the allocated GUID and device list, and then throws the exception. |
| XML construction failure after binding | `BuildAndStartVmTask` attempts to release the devices bound in this operation and then propagates the error. |
| libvirt has defined the VM but startup fails | `VMClient` attempts to undefine it with `VIR_DOMAIN_UNDEFINE_NVRAM`, and the outer creation task then attempts to release the devices. |
| Device release also fails during creation | The release failure is logged, and `BuildAndStartVmTask` retains the original creation exception it caught. The resource state must be further verified. |

## 7. Deletion and Unbinding Design

The deletion route executes `DeleteVmTask → UnbindNpuDeviceTask` in the following order:

1. Query the libvirt domain by VM name and read the `source/businstance/@guid` of the UB controller in the XML. The current deletion logic takes the first UB controller, which corresponds to the flow that automatically generates one controller.
2. If the VM is running, call `destroy()` to force it to stop, and then call `undefineFlags(VIR_DOMAIN_UNDEFINE_NVRAM)` to undefine it and handle NVRAM.
3. Write the original bus instance GUID into the task context.
4. Query the UBS Engine inventory again, select devices whose `bus_guid` is the same as this GUID, construct a `device_id/device_type` list, and call `free_devices()`.

When a regular VM has no UB controller, the GUID to unbind is empty and the unbinding task is skipped. The deletion flow does not delete VM disk files.

The separate `/npu/unbind` only releases devices by bus instance and does not stop or undefine the VM. If the VM has already been undefined but unbinding fails, the original bus GUID must be retained and unbinding must be handled separately after verifying the device state. Recovery cannot be achieved by deleting the already nonexistent VM by name again.

UBDM currently has no persistent device mapping database of its own: device ownership comes from the UBS Engine inventory, and the association between VMs and bus instances comes from the libvirt XML. The request context only stores intermediate data for the current operation.

## 8. Runtime Configuration, Logs, and Source Code Entry Points

RPM configures the service to run as the `ub-device-manager` user. systemd creates the runtime directory, and the program sets the UDS permissions to `0660` after startup. The calling user must have access permission to this socket. The permissions for the service account to access UBS Engine and libvirt and to read Type 131 through sudo are configured by the corresponding components.

The service account connects to local libvirt through `qemu:///system`. During deployment, set `auth_unix_rw = "none"` in `/etc/libvirt/libvirtd.conf` to disable connection authentication on the libvirt Unix read/write socket. The service account must still have file access permission to this socket. After the change, restart libvirtd. For the procedure, see [Installation and Deployment Guide](./install.md#222-installing-virtualization-components).

Logs are written by default to `/var/log/ub_device_manager/ub_device_manager.log`, supporting rotation, compression, and optional standard output. Request IDs correlate logs within the same request through ContextVar, and control characters are filtered from log messages and CLI output.

| Source Code Entry Point | Corresponding Design |
| --- | --- |
| [run.py](../../ub_device_manager/run.py), [factory.py](../../ub_device_manager/common/factory.py) | Service startup, route composition, middleware, and error handling. |
| [app/models.py](../../ub_device_manager/app/models.py), [vm_app.py](../../ub_device_manager/app/vm_app.py), [npu_app.py](../../ub_device_manager/app/npu_app.py) | Server-side models and business task chain entry points. |
| [async_task_framework.py](../../ub_device_manager/common/async_task_framework.py) | Task chains, context, and in-process locks. |
| [npu_client.py](../../ub_device_manager/domain/npu/npu_client.py), [device_selector.py](../../ub_device_manager/domain/npu/device_selector.py), [npu_tasks.py](../../ub_device_manager/domain/npu/npu_tasks.py) | UBS Engine adaptation, device selection, binding, and unbinding. |
| [affinity_policy.py](../../ub_device_manager/domain/npu/affinity_policy.py), [host_topology.py](../../ub_device_manager/domain/npu/host_topology.py), [vm_memory_affinity.py](../../ub_device_manager/domain/vm/vm_memory_affinity.py) | Affinity policies, FE and host topology, and memory binding parsing. |
| [vm_tasks.py](../../ub_device_manager/domain/vm/vm_tasks.py), [vm_client.py](../../ub_device_manager/domain/vm/vm_client.py) | Creation, deletion, libvirt calls, and compensation. |
| [vm_xml_builder.py](../../ub_device_manager/domain/vm/vm_xml_builder.py), [vm_smbios.py](../../ub_device_manager/domain/vm/vm_smbios.py) | XML conversion and Type 131 reading and parsing. |
| [ub_dm_sdk](../../ub_device_manager/ub_dm_sdk), [ub_device_manager_cli.py](../../ub_device_manager/ub_device_manager_cli.py), [openapi.yaml](../../ub_device_manager/openapi.yaml) | SDK wrappers, CLI generation, and interface contracts. |

Existing unit tests isolate UBS Engine, libvirt, and external commands through stubs and mocks to verify parameter handling, device selection, XML conversion, and exception branches. Real drivers, firmware, device access, and guest NPU functions must still be verified on an associated server. For how to run the tests, see [Unit Test Guide](./test.md).
