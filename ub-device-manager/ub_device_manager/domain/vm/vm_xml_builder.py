##########################################################################################################
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
#
# ub-device-manager is licensed under the Mulan PSL v2.
# You can use this software according to the terms and conditions of the Mulan PSL v2.
# You may obtain a copy of Mulan PSL v2 at:
#      http://license.coscl.org.cn/MulanPSL2
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
# See the Mulan PSL v2 for more details.
##########################################################################################################
from __future__ import annotations
from typing import Any

from defusedxml.ElementTree import fromstring, tostring

from ub_device_manager.app.models import BindNpuDeviceResult
from ub_device_manager.domain.vm.vm_smbios import SmbiosType131


QEMU_NS = "http://libvirt.org/schemas/domain/qemu/1.0"
DEFAULT_IOMMUFD_ID = "1"
UB_CONTROLLER_EID = "0x1"
UB_HOSTDEV_EID_OFFSET = 2
GUID_CONTROLLER_TYPE_VALUE = "2"
GUID_CONTROLLER_TYPE_INDEX = 3
MIN_GUID_PARTS_FOR_CONTROLLER_TYPE = 4
CCA_MACHINE_TYPE = "virt-8.2"
CCA_MACHINE_OPTIONS = (
    "confidential-guest-support=rme0,usb=off,gic-version=3,"
    "dump-guest-core=off,acpi=on,its=on,kernel_irqchip=on"
)


Element = type(fromstring("<domain/>"))


class VmXmlBuilder:
    def validate_input_xml(self, xml: str, cvm: bool = False) -> None:
        root = fromstring(xml)
        self._validate_input_xml(root)
        if cvm:
            self._validate_cvm_input(root)

    def build(
        self,
        xml: str,
        bind_result: BindNpuDeviceResult,
        smbios_type131: SmbiosType131 | None = None,
        cvm: bool = False,
    ) -> str:
        bus_guid = bind_result.bus_guid
        devices = [device.model_dump() for device in bind_result.devices]
        tid = bind_result.tid
        uba = bind_result.uba
        size = bind_result.size

        if not devices:
            raise ValueError("bind result devices is empty")
        if not bus_guid:
            raise ValueError("bus_guid is required to build UB VM XML")

        root = fromstring(xml)

        devices_node = self._get_or_create_devices(root)
        iommufd_id = self._ensure_iommufds(root)
        if cvm:
            self._add_cca_configuration(root)
            iommufd_id = None

        self._add_ub_controller(devices_node, bus_guid, len(devices))
        for index, device in enumerate(devices):
            self._add_ub_hostdev(devices_node, device, index, iommufd_id)
        self._add_iommu(devices_node)
        self._append_qemu_args(root, "-device", f"ubmem_vmmu,tid={tid},uba={uba},size={size}")
        if smbios_type131 is not None:
            self._add_smbios_type131(root, smbios_type131)

        self._ensure_qemu_namespace(root)
        self._indent_xml(root)
        return tostring(root, encoding="unicode")

    def _validate_cvm_input(self, root: Element) -> None:
        os_type = root.find("os/type")
        if os_type is None:
            raise ValueError("CVM XML requires os/type")

        if os_type.get("arch") != "aarch64":
            raise ValueError("CVM requires aarch64 architecture")

        if os_type.get("machine") != CCA_MACHINE_TYPE:
            raise ValueError(f"CVM requires {CCA_MACHINE_TYPE} machine")

        if root.find("launchSecurity") is not None:
            raise ValueError("CVM input XML already contains launchSecurity")

        if root.find(f"{{{QEMU_NS}}}commandline") is not None:
            raise ValueError("CVM input XML already contains qemu:commandline")

    def _add_cca_configuration(self, root: Element) -> None:
        self._add_child(root, "launchSecurity", **{"type": "cca", "hisi-cca-enable": "yes"})
        self._append_qemu_args(root, "-machine", f"{CCA_MACHINE_TYPE},{CCA_MACHINE_OPTIONS}")

    def _add_smbios_type131(self, root: Element, info: SmbiosType131) -> None:
        os_node = self._find_direct_child(root, "os")
        if os_node is None:
            raise ValueError("VM XML does not contain os element for SMBIOS configuration")
        smbios = self._find_direct_child(os_node, "smbios")
        if smbios is None:
            smbios = self._add_child(os_node, "smbios")
        smbios.set("mode", "sysinfo")

        sysinfo = next((node for node in self._find_direct_children(root, "sysinfo")
                        if node.get("type") == "smbios"), None)
        if sysinfo is None:
            sysinfo = root.makeelement("sysinfo", {"type": "smbios"})
            root.insert(list(root).index(os_node), sysinfo)
        for old in self._find_direct_children(sysinfo, "type131"):
            sysinfo.remove(old)
        type131 = self._add_child(sysinfo, "type131")
        self._add_child(type131, "entry", **{
            "flag": str(info.flag),
            "pod_id": str(info.pod_id),
            "slot_id": str(info.slot_id),
            "mesh_type": str(info.mesh_type),
            "super_pod_id": str(info.super_pod_id),
            "served_index": str(info.served_index),
            "type_name": info.type_name,
        })

    def _validate_input_xml(self, root: Element) -> None:
        if self._local_name(root.tag) != "domain":
            raise ValueError("VM XML root must be domain")
        if self._has_element(root, "controller", "type", "ub"):
            raise ValueError("VM XML already contains UB controller")
        if self._has_element(root, "hostdev", "type", "ub"):
            raise ValueError("VM XML already contains UB hostdev")
        if self._has_element(root, "arg", "value", "ubmem_vmmu", contains=True):
            raise ValueError("VM XML already contains ubmem_vmmu qemu argument")
        for iommufds in self._find_direct_children(root, "iommufds"):
            value = (iommufds.text or "").strip()
            if value and value != DEFAULT_IOMMUFD_ID:
                raise ValueError(f"unsupported iommufds value: {value}, expected {DEFAULT_IOMMUFD_ID}")

    @staticmethod
    def _ensure_qemu_namespace(root: Element) -> None:
        root.set("xmlns:qemu", QEMU_NS)
        namespace = f"{{{QEMU_NS}}}"
        for node in root.iter():
            if node.tag.startswith(namespace):
                node.tag = "qemu:" + node.tag[len(namespace):]
            for key in list(node.attrib):
                if key.startswith(namespace):
                    node.set("qemu:" + key[len(namespace):], node.attrib.pop(key))

    def _get_or_create_devices(self, root: Element) -> Element:
        devices_node = self._find_direct_child(root, "devices")
        if devices_node is None:
            devices_node = self._add_child(root, "devices")
        return devices_node

    def _ensure_iommufds(self, root: Element) -> str:
        iommufds = self._find_direct_child(root, "iommufds")
        if iommufds is not None:
            value = (iommufds.text or "").strip()
            if not value:
                iommufds.text = DEFAULT_IOMMUFD_ID
                return DEFAULT_IOMMUFD_ID
            if value != DEFAULT_IOMMUFD_ID:
                raise ValueError(f"unsupported iommufds value: {value}, expected {DEFAULT_IOMMUFD_ID}")
            return value

        iommufds = root.makeelement("iommufds", {})
        iommufds.text = DEFAULT_IOMMUFD_ID
        devices_node = self._find_direct_child(root, "devices")
        insert_index = list(root).index(devices_node) if devices_node is not None else len(root)
        root.insert(insert_index, iommufds)
        return DEFAULT_IOMMUFD_ID

    def _add_ub_controller(
        self,
        devices_node: Element,
        bus_instance_guid: str,
        device_count: int,
    ) -> None:
        controller = self._add_child(devices_node, "controller", type="ub", index="0")
        self._add_child(controller, "model", name="ubc")
        self._add_child(controller, "ports", num=str(device_count))
        self._add_child(controller, "alias", name="ubc.0")

        source = self._add_child(controller, "source")
        self._add_child(source, "businstance", guid=bus_instance_guid)
        self._add_child(
            controller,
            "address",
            type="ub",
            eid=UB_CONTROLLER_EID,
            guid=self._build_address_guid_from_bus(bus_instance_guid),
        )

    def _add_ub_hostdev(
        self,
        devices_node: Element,
        device: dict[str, Any],
        index: int,
        iommufd_id: str | None,
    ) -> None:
        device_guid = device.get("guid")
        if not device_guid:
            raise ValueError(f"UB device guid is required to build VM XML, device: {device}")

        hostdev = self._add_child(
            devices_node,
            "hostdev",
            mode="subsystem",
            type="ub",
            managed="yes",
        )
        if iommufd_id is not None:
            hostdev.set("iommufd", iommufd_id)
        self._add_child(hostdev, "driver", name="vfio")
        source = self._add_child(hostdev, "source")
        self._add_child(source, "address", guid=device_guid)
        self._add_child(
            hostdev,
            "address",
            type="ub",
            eid=hex(index + UB_HOSTDEV_EID_OFFSET),
            guid=device_guid,
        )
        self._add_child(hostdev, "alias", name=f"ub-{index}")
        ports = self._add_child(hostdev, "ports", num="1")
        self._add_child(ports, "port", index="0", teid="0x1", tport=str(index))

    def _add_iommu(self, devices_node: Element) -> None:
        for iommu in self._find_direct_children(devices_node, "iommu"):
            if iommu.get("model") == "ummu":
                return
        self._add_child(devices_node, "iommu", model="ummu")

    def _append_qemu_args(self, root: Element, option: str, value: str) -> None:
        qemu_commandline = root.find(f"{{{QEMU_NS}}}commandline")
        if qemu_commandline is None:
            qemu_commandline = root.makeelement(f"{{{QEMU_NS}}}commandline", {})
            root.insert(0, qemu_commandline)
        self._add_child(qemu_commandline, f"{{{QEMU_NS}}}arg", value=option)
        self._add_child(qemu_commandline, f"{{{QEMU_NS}}}arg", value=value)

    @staticmethod
    def _add_child(parent: Element, tag: str, **attributes: str) -> Element:
        child = parent.makeelement(tag, attributes)
        parent.append(child)
        return child

    def _indent_xml(self, node: Element, prefix: str = "\n") -> None:
        if not len(node):
            return
        child_prefix = prefix + "  "
        if not (node.text or "").strip():
            node.text = child_prefix
        for index, child in enumerate(node):
            self._indent_xml(child, child_prefix)
            if not (child.tail or "").strip():
                child.tail = prefix if index == len(node) - 1 else child_prefix

    def _has_element(
        self,
        root: Element,
        local_name: str,
        attr_name: str,
        attr_value: str,
        contains: bool = False,
    ) -> bool:
        for element in root.iter():
            if self._local_name(element.tag) != local_name:
                continue
            value = element.get(attr_name, "")
            if contains and attr_value in value:
                return True
            if not contains and value == attr_value:
                return True
        return False

    def _find_direct_child(self, root: Element, local_name: str) -> Element | None:
        for child in list(root):
            if self._local_name(child.tag) == local_name:
                return child
        return None

    def _find_direct_children(self, root: Element, local_name: str) -> list[Element]:
        return [child for child in list(root) if self._local_name(child.tag) == local_name]

    def _local_name(self, tag: str) -> str:
        return tag.rsplit("}", 1)[-1] if "}" in tag else tag

    def _build_address_guid_from_bus(self, bus_instance_guid: str) -> str:
        parts = bus_instance_guid.split("-")
        if len(parts) < MIN_GUID_PARTS_FOR_CONTROLLER_TYPE:
            return bus_instance_guid
        parts[GUID_CONTROLLER_TYPE_INDEX] = GUID_CONTROLLER_TYPE_VALUE
        return "-".join(parts)
