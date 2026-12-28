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
"""Unit tests for :mod:`ub_device_manager.domain.npu.npu_tasks`."""
from unittest.mock import AsyncMock, patch

import pytest
from test.helpers import run_task

from ub_device_manager.app.models import (
    BindNpuDeviceRequest,
    BindNpuDeviceResult,
    BoundUbDevice,
    CreateVmRequest,
)
from ub_device_manager.constants import (
    BIND_REQUEST_CONTEXT_KEY,
    BIND_RESULT_CONTEXT_KEY,
    BOUND_DEVICES_CONTEXT_KEY,
    CREATE_VM_REQUEST_CONTEXT_KEY,
    H2N_NIC_PAIRS_CONTEXT_KEY,
    H2N_REQUIRED_CONTEXT_KEY,
    NPU_LIST_CONTEXT_KEY,
    UNBIND_REQUEST_CONTEXT_KEY,
)
from ub_device_manager.domain.npu import npu_client as npu_client_module
from ub_device_manager.domain.npu.npu_client import AffinityDeviceInfo, NpuClient, ProductType, UbDeviceInfo
from ub_device_manager.domain.npu.npu_tasks import (
    BindNpuDeviceTask,
    ConfigureNpuNicTask,
    QueryNpuTask,
    UnbindNpuDeviceTask,
)
from ub_device_manager.exceptions import (
    H2NRequirementFailed,
    InvalidBindDeviceRequest,
    NicConfigurationFailed,
    ResolveNpuDevicesFailed,
    UnbindDeviceFailed,
    UnbindDeviceNotFound,
)

MAC_1 = "02:00:00:00:00:01"


def bind_result():
    return BindNpuDeviceResult(
        tid=1,
        uba=2,
        size=3,
        bus_guid="bus-1",
        devices=[BoundUbDevice(id="0-1", guid="guid-0-1", type="NPU")],
    )


def device(device_id, device_type="NPU", bus_guid=None):
    return UbDeviceInfo(id=device_id, type=device_type, guid=f"guid-{device_id}", bus_guid=bus_guid)


class TestQueryNpuTask:
    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    async def test_keeps_only_npu_devices(self, mock_get):
        mock_get.return_value = [device("0-1"), device("1-1", "NIC_VFE")]

        context = await run_task(QueryNpuTask())

        assert [item.id for item in context.get(NPU_LIST_CONTEXT_KEY)] == ["0-1"]


class TestBindNpuDeviceTaskShouldRun:
    async def test_skips_when_no_bind_request(self):
        assert await BindNpuDeviceTask().should_run() is False

    async def test_runs_when_bind_request_present(self):
        task = BindNpuDeviceTask()
        task.context.set(BIND_REQUEST_CONTEXT_KEY, BindNpuDeviceRequest(upi="0x1", count=1))

        assert await task.should_run() is True


class TestBindNpuDeviceRequestValidation:
    @pytest.mark.parametrize(
        ("payload", "message"),
        [
            (BindNpuDeviceRequest.model_construct(upi="zz", ids=None, count=1, need_nic=False), "hexadecimal"),
            (BindNpuDeviceRequest.model_construct(upi="0x0", ids=None, count=1, need_nic=False), "range"),
            (BindNpuDeviceRequest(upi="0x1"), "exactly one"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1"], count=1), "exactly one"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1", "1-1"]), "repetitive"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1"], need_nic=True, mac_list=[MAC_1, "02:00:00:00:00:02"]), "one MAC address per NPU"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1"], need_nic=True, mac_list=["not-a-mac"]), "Invalid MAC address"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1"], need_nic=True, mac_list=["ff:00:00:00:00:01"]), "must be unicast"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1"], need_nic=True, mac_list=["00:00:00:00:00:00"]), "must not be all zeros"),
            (BindNpuDeviceRequest(upi="0x1", count=2, need_nic=True, mac_list=[MAC_1, MAC_1]), "duplicated"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1"], mac_list=[MAC_1]), "mac_list requires need_nic"),
            (BindNpuDeviceRequest(upi="0x1", ids=["1-1"], svlan=1), "svlan requires need_nic"),
            # An empty list is rejected by the request model; bypass it to keep the task-level guard covered.
            (BindNpuDeviceRequest.model_construct(
                upi="0x1", ids=["1-1"], count=None, need_nic=True, mac_list=[], svlan=None), "mac_list must not be empty"),
            # Out-of-range SVLAN is rejected by the request model; bypass it to keep the task-level guard covered.
            (BindNpuDeviceRequest.model_construct(
                upi="0x1", ids=["1-1"], count=None, need_nic=True, mac_list=None, svlan=0), "SVLAN must be in range"),
            (BindNpuDeviceRequest.model_construct(
                upi="0x1", ids=["1-1"], count=None, need_nic=True, mac_list=None, svlan=4095), "SVLAN must be in range"),
        ],
    )
    async def test_invalid_requests_are_rejected(self, payload, message):
        with pytest.raises(InvalidBindDeviceRequest, match=message):
            BindNpuDeviceTask._validate_request(payload)

    async def test_accepts_mac_list_for_need_nic(self):
        BindNpuDeviceTask._validate_request(
            BindNpuDeviceRequest(upi="0x1", count=2, need_nic=True,
                                 mac_list=[MAC_1, "02:00:00:00:00:02"]),
        )

    async def test_generates_random_mac_list_when_omitted(self):
        request = BindNpuDeviceRequest(upi="0x1", count=2, need_nic=True)

        BindNpuDeviceTask._validate_request(request)

        assert len(request.mac_list) == 2
        assert len(set(request.mac_list)) == 2
        for mac in request.mac_list:
            assert npu_client_module.SAFE_MAC_ADDRESS.fullmatch(mac)
            assert mac.startswith("02:")

    async def test_mac_list_is_case_insensitive_when_checking_duplicates(self):
        with pytest.raises(InvalidBindDeviceRequest, match="duplicated"):
            BindNpuDeviceTask._validate_request(
                BindNpuDeviceRequest(upi="0x1", count=2, need_nic=True,
                                     mac_list=["02:00:00:00:00:0A", "02:00:00:00:00:0a"]),
            )

    async def test_explicit_ids_determine_mac_count(self):
        request = BindNpuDeviceRequest(ids=["1-1", "1-2", "1-3"], need_nic=True)

        BindNpuDeviceTask._validate_request(request)

        assert len(request.mac_list) == len(request.ids)


class TestBindNpuDeviceTaskExecute:
    @patch.object(NpuClient, "get_product_type", new_callable=AsyncMock,
                  side_effect=RuntimeError("unknown product type"))
    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    @patch.object(NpuClient, "bind_devices", new_callable=AsyncMock)
    async def test_product_type_failure_prevents_allocation(self, mock_bind, mock_get, mock_type):
        npu = device("0-1")
        npu.affinity_devs = [
            AffinityDeviceInfo(device_id="2-1", device_type="NIC_PFE"),
            AffinityDeviceInfo(device_id="1-7", device_type="NIC_VFE"),
        ]
        mock_get.return_value = [npu, device("2-1", "NIC_PFE"), device("1-7", "NIC_VFE")]

        with pytest.raises(H2NRequirementFailed, match="unknown product type") as caught:
            await run_task(
                BindNpuDeviceTask(),
                {BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", ids=["0-1"], need_nic=True, mac_list=[MAC_1])},
            )
        assert caught.value.detail.endswith(".")
        mock_bind.assert_not_awaited()

    @pytest.mark.parametrize("product_type, required", [
        (ProductType.SERVER, True), (ProductType.POD_16_1825, False), (ProductType.POD_32_1825, False),
    ])
    @patch.object(NpuClient, "get_product_type", new_callable=AsyncMock)
    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    @patch.object(NpuClient, "bind_devices", new_callable=AsyncMock, return_value=("bus-1", 1, 2, 3))
    async def test_server_type_controls_h2n(self, mock_bind, mock_get, mock_type, product_type, required):
        mock_type.return_value = product_type
        npu = device("0-1")
        npu.affinity_devs = [
            AffinityDeviceInfo(device_id="2-1", device_type="NIC_PFE"),
            AffinityDeviceInfo(device_id="1-7", device_type="NIC_VFE"),
        ]
        mock_get.return_value = [npu, device("2-1", "NIC_PFE"), device("1-7", "NIC_VFE")]

        context = await run_task(
            BindNpuDeviceTask(),
            {BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", ids=["0-1"], need_nic=True, mac_list=[MAC_1])},
        )

        assert context.get(H2N_NIC_PAIRS_CONTEXT_KEY) == [("guid-2-1", "7")]
        assert context.get(H2N_REQUIRED_CONTEXT_KEY) is required
        mock_type.assert_awaited_once()

    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    @patch.object(NpuClient, "bind_devices", new_callable=AsyncMock)
    async def test_binds_explicit_device_and_sets_context(self, mock_bind, mock_get):
        mock_get.return_value = [device("0-1")]
        mock_bind.return_value = ("bus-1", 1, 2, 3)

        context = await run_task(
            BindNpuDeviceTask(),
            {BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x0f", ids=["0-1"])},
        )

        params = mock_bind.call_args.args[0]
        assert params.upi == "0x0f"
        assert params.hot_reset is False
        assert [(item.device_id, item.device_type) for item in params.device_list] == [("0-1", "NPU")]
        assert context.get(BOUND_DEVICES_CONTEXT_KEY) == [{"id": "0-1", "guid": "guid-0-1", "type": "NPU"}]
        assert context.get(BIND_RESULT_CONTEXT_KEY).bus_guid == "bus-1"

    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    @patch.object(NpuClient, "bind_devices", new_callable=AsyncMock)
    async def test_cvm_create_request_enables_hot_reset(self, mock_bind, mock_get):
        mock_get.return_value = [device("0-1")]
        mock_bind.return_value = ("bus-1", 1, 2, 3)

        await run_task(BindNpuDeviceTask(), {
            BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", count=1),
            CREATE_VM_REQUEST_CONTEXT_KEY: CreateVmRequest(
                upi="0x1", xml_text="<domain/>", npu_count=1, cvm=True,
            ),
        })

        assert mock_bind.call_args.args[0].hot_reset is True

    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    @patch.object(NpuClient, "bind_devices", new_callable=AsyncMock)
    async def test_binds_by_count(self, mock_bind, mock_get):
        mock_get.return_value = [device("0-1"), device("0-2")]
        mock_bind.return_value = ("bus-1", 1, 2, 3)

        await run_task(
            BindNpuDeviceTask(),
            {BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", count=2)},
        )

        params = mock_bind.call_args.args[0]
        assert [item.device_id for item in params.device_list] == ["0-1", "0-2"]

    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    async def test_resolution_failure_is_wrapped(self, mock_get):
        mock_get.return_value = [device("0-1")]

        with pytest.raises(ResolveNpuDevicesFailed):
            await run_task(
                BindNpuDeviceTask(),
                {BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", ids=["9-9"])},
            )


class TestConfigureNpuNicTaskShouldRun:
    async def test_skips_when_no_bind_request(self):
        assert await ConfigureNpuNicTask().should_run() is False

    async def test_skips_when_need_nic_is_false(self):
        task = ConfigureNpuNicTask()
        task.context.set(BIND_REQUEST_CONTEXT_KEY, BindNpuDeviceRequest(upi="0x1", count=1))

        assert await task.should_run() is False

    async def test_skips_when_vm_creation_chain_handles_configuration(self):
        task = ConfigureNpuNicTask()
        task.context.set(BIND_REQUEST_CONTEXT_KEY,
                         BindNpuDeviceRequest(upi="0x1", count=1, need_nic=True, mac_list=[MAC_1]))
        task.context.set(CREATE_VM_REQUEST_CONTEXT_KEY, object())
        task.context.set(BIND_RESULT_CONTEXT_KEY, bind_result())

        assert await task.should_run() is False

    async def test_skips_without_bind_result(self):
        task = ConfigureNpuNicTask()
        task.context.set(BIND_REQUEST_CONTEXT_KEY,
                         BindNpuDeviceRequest(upi="0x1", count=1, need_nic=True, mac_list=[MAC_1]))

        assert await task.should_run() is False

    async def test_runs_for_standalone_bind_request(self):
        task = ConfigureNpuNicTask()
        task.context.set(BIND_REQUEST_CONTEXT_KEY,
                         BindNpuDeviceRequest(upi="0x1", count=1, need_nic=True, mac_list=[MAC_1]))
        task.context.set(BIND_RESULT_CONTEXT_KEY, bind_result())

        assert await task.should_run() is True


class TestConfigureNpuNicTaskExecute:
    @patch.object(NpuClient, "configure_nics", new_callable=AsyncMock, return_value=[("eth0", "7")])
    async def test_configures_nic_pairs_with_mac_list(self, mock_configure):
        await run_task(
            ConfigureNpuNicTask(),
            {
                BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", count=1, need_nic=True,
                                                              mac_list=[MAC_1]),
                BIND_RESULT_CONTEXT_KEY: bind_result(),
                H2N_NIC_PAIRS_CONTEXT_KEY: [("pfe-1", "7")],
            },
        )

        mock_configure.assert_awaited_once_with([("pfe-1", "7")], [MAC_1], svlan=None)

    @patch.object(NpuClient, "configure_nics", new_callable=AsyncMock, return_value=[("eth0", "7")])
    async def test_passes_requested_svlan(self, mock_configure):
        await run_task(
            ConfigureNpuNicTask(),
            {
                BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", count=1, need_nic=True,
                                                              mac_list=[MAC_1], svlan=300),
                BIND_RESULT_CONTEXT_KEY: bind_result(),
                H2N_NIC_PAIRS_CONTEXT_KEY: [("pfe-1", "7")],
            },
        )

        mock_configure.assert_awaited_once_with([("pfe-1", "7")], [MAC_1], svlan=300)

    @patch.object(NpuClient, "free_devices", new_callable=AsyncMock)
    @patch.object(NpuClient, "configure_nics", new_callable=AsyncMock, side_effect=RuntimeError("set failed"))
    async def test_failure_releases_devices_and_is_wrapped(self, mock_configure, mock_free):
        with pytest.raises(NicConfigurationFailed, match="NIC MAC/VFE configuration failed"):
            await run_task(
                ConfigureNpuNicTask(),
                {
                    BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", count=1, need_nic=True,
                                                                  mac_list=[MAC_1]),
                    BIND_RESULT_CONTEXT_KEY: bind_result(),
                    H2N_NIC_PAIRS_CONTEXT_KEY: [("pfe-1", "7")],
                },
            )

        mock_free.assert_awaited_once_with("bus-1", [{"device_id": "0-1", "device_type": "NPU"}])

    @patch.object(NpuClient, "free_devices", new_callable=AsyncMock, side_effect=RuntimeError("free failed"))
    @patch.object(NpuClient, "configure_nics", new_callable=AsyncMock, side_effect=RuntimeError("set failed"))
    async def test_release_failure_keeps_original_error(self, mock_configure, mock_free):
        with pytest.raises(NicConfigurationFailed, match="NIC MAC/VFE configuration failed"):
            await run_task(
                ConfigureNpuNicTask(),
                {
                    BIND_REQUEST_CONTEXT_KEY: BindNpuDeviceRequest(upi="0x1", count=1, need_nic=True,
                                                                  mac_list=[MAC_1]),
                    BIND_RESULT_CONTEXT_KEY: bind_result(),
                },
            )

        mock_free.assert_awaited_once()


class TestUnbindNpuDeviceTaskShouldRun:
    async def test_skips_when_bus_guid_absent(self):
        assert await UnbindNpuDeviceTask().should_run() is False

    async def test_skips_when_bus_guid_empty(self):
        task = UnbindNpuDeviceTask()
        task.context.set(UNBIND_REQUEST_CONTEXT_KEY, "")

        assert await task.should_run() is False

    async def test_runs_when_bus_guid_present(self):
        task = UnbindNpuDeviceTask()
        task.context.set(UNBIND_REQUEST_CONTEXT_KEY, "bus-1")

        assert await task.should_run() is True


class TestUnbindNpuDeviceTaskExecute:
    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    @patch.object(NpuClient, "free_devices", new_callable=AsyncMock)
    async def test_frees_devices_bound_to_bus_guid(self, mock_free, mock_get):
        mock_get.return_value = [device("0-1", bus_guid="bus-1"), device("0-2")]

        await run_task(UnbindNpuDeviceTask(), {UNBIND_REQUEST_CONTEXT_KEY: "bus-1"})

        mock_free.assert_called_once_with("bus-1", [{"device_id": "0-1", "device_type": "NPU"}])

    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock, return_value=[])
    async def test_no_bound_devices_raises(self, mock_get):
        with pytest.raises(UnbindDeviceNotFound):
            await run_task(UnbindNpuDeviceTask(), {UNBIND_REQUEST_CONTEXT_KEY: "bus-1"})

    @patch.object(NpuClient, "free_devices", new_callable=AsyncMock, side_effect=RuntimeError("free failed"))
    @patch.object(NpuClient, "get_host_ub_devices", new_callable=AsyncMock)
    async def test_free_failure_is_wrapped(self, mock_get, mock_free):
        mock_get.return_value = [device("0-1", bus_guid="bus-1")]

        with pytest.raises(UnbindDeviceFailed):
            await run_task(UnbindNpuDeviceTask(), {UNBIND_REQUEST_CONTEXT_KEY: "bus-1"})
