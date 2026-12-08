# ub-device-manager Configuration File

## 1. Configuration File Location

After RPM installation, the configuration file is located at:

```text
/etc/ub_device_manager/ub_device_manager.toml
```

## 2. Default Configuration

The configuration file uses the TOML format. The default content is as follows:

```toml
title = "UB Device Manager"

[log]
level = "INFO"
max_file_size = "10 MB"
max_file_count = 10
stdout = false

[vm]
max_xml_size = "1 MB"

[h2n]
mode = "server_type"
wait_timeout = 300
poll_interval = 2
probe_timeout = 3
healthy_stable_duration = 10
sysfs_root = "/sys/bus/ub/devices"
```

## 3. Configuration Items

| Item | Default Value | Description |
| --- | --- | --- |
| `title` | `"UB Device Manager"` | Title of the configuration file. |
| `log.level` | `"INFO"` | Log level. Supported values are `DEBUG`, `INFO`, and `ERROR`. |
| `log.max_file_size` | `"10 MB"` | Rotation threshold for a single log file. The log file is archived when its content exceeds this value. |
| `log.max_file_count` | `10` | Maximum number of rotated log files to retain. |
| `log.stdout` | `false` | Whether to also write logs to standard output. |
| `vm.max_xml_size` | `"1 MB"` | Maximum size of the base XML accepted for VM creation. XML files exceeding this limit are rejected. |
| `h2n.mode` | `"server_type"` | Host To NPU (H2N) detection policy. See the following section for the conditions under which each mode applies. |
| `h2n.wait_timeout` | `300` | Maximum time to wait for the first healthy state, in seconds. Value range: 1–3600. |
| `h2n.poll_interval` | `2` | Interval between consecutive probes, in seconds. Value range: 0.1–60. |
| `h2n.probe_timeout` | `3` | Timeout of a single probe or a `server_type` product type query, in seconds. Value range: 0.1–60. |
| `h2n.healthy_stable_duration` | `10` | Duration for which the healthy state must be maintained continuously once it is first reached, in seconds. Value range: 0–300, and the value must not exceed `wait_timeout`. |
| `h2n.sysfs_root` | `"/sys/bus/ub/devices"` | Root directory from which the device `guid` and `fault_mgr_state` are read. You can point this to a simulated directory during testing. |

> [!NOTE]
> The log file is fixed at `/var/log/ub_device_manager/ub_device_manager.log`.

The H2N policy takes effect only when a NIC Virtual Function Entity (VFE) is selected for this creation. No detection is performed for regular virtual machines (VMs) or VMs with NPU passthrough only. When detection is required, verify SMBIOS Type 131 first, and then check the associated PFE links before configuring the VF MAC:

| `h2n.mode` | Applicable Conditions and Behavior |
| --- | --- |
| `server_type` (default) | Queries the local UBS Engine product type. Detection is performed for `SERVER` and skipped for `POD_16_1825` and `POD_32_1825`. If the query fails, times out, or returns an unknown value, VM creation fails. This mode applies to deployments where detection is required only on servers. |
| `all` | Does not query the product type and always performs detection when a NIC VFE is selected. This mode applies when detection is required for all relevant deployments, or in test environments that force validation of the detection flow. |
| `disabled` | Skips detection but still configures the NIC/VF MAC. Use this mode only when the H2N link check is confirmed unnecessary. |

Detection requires the `fault_mgr_state` of each associated Physical Function Entity (PFE) to be `PF/IDLE` or `PPF/IDLE` and requires the healthy state to persist for `healthy_stable_duration`. If detection fails, the VF MAC is not configured and the VM is not started. H2N configuration items are validated at service startup; invalid values prevent the service from starting.

## 4. Modifying the Configuration and Applying Changes

After modifying the configuration file, wait for ongoing operations to complete, and then restart the service to apply the changes:

```bash
systemctl restart ub-device-manager
systemctl status ub-device-manager --no-pager
```

For installation and startup procedures, see the [Installation and Deployment Guide](./install.md).
