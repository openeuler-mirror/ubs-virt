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
"""Unit tests for :mod:`ub_device_manager.app.ssu_app`.

Covers query (list/show), delete, alloc, attach and detach endpoints.
"""
from unittest.mock import patch

import pytest
from fastapi.testclient import TestClient
from test.helpers import make_fake_chain

from ub_device_manager.app import ssu_app
from ub_device_manager.app.models import SsuInfo
from ub_device_manager.constants import (
    SSU_ALLOC_RESULT_CONTEXT_KEY,
    SSU_LIST_CONTEXT_KEY,
    SSU_SHOW_RESULT_CONTEXT_KEY,
    SSU_SPACE_ATTACH_RESULT_CONTEXT_KEY,
)


@pytest.fixture
def client():
    return TestClient(ssu_app.app)


def ssu_info(name="vol"):
    return SsuInfo(name=name, strategy=2, namespace_cnt=0, namespaces=[])


ALLOC_BODY = {
    "name": "vol",
    "ns_size_gb": 1,
    "ns_num": 1,
    "lba_format": 512,
    "strategy": 2,
}
VALID_EID = "be10:0123:4567:003f:89ab:cdef:0123:4567"


class TestQueryEndpoints:
    @patch.object(ssu_app, "AsyncTaskChain", make_fake_chain({SSU_LIST_CONTEXT_KEY: [ssu_info("a"), ssu_info("b")]}))
    async def test_list_ssu(self, client):
        response = client.get("/ssu")

        assert [item["name"] for item in response.json()] == ["a", "b"]

    @patch.object(ssu_app, "AsyncTaskChain", make_fake_chain({SSU_SHOW_RESULT_CONTEXT_KEY: ssu_info("vol")}))
    async def test_show_ssu(self, client):
        response = client.get("/ssu/vol")

        assert response.status_code == 200
        assert response.json()["name"] == "vol"


class TestAllocAndDeleteEndpoints:
    @patch.object(ssu_app, "AsyncTaskChain", make_fake_chain({SSU_ALLOC_RESULT_CONTEXT_KEY: ssu_info("vol")}))
    async def test_alloc(self, client):
        response = client.post("/ssu/alloc", json=ALLOC_BODY)

        assert response.status_code == 200
        assert response.json()["name"] == "vol"

    async def test_alloc_rejects_invalid_body(self, client):
        response = client.post("/ssu/alloc", json={"name": "vol", "ns_size_gb": 0, "ns_num": 1, "lba_format": 512, "strategy": 2})

        assert response.status_code == 422

    @patch.object(ssu_app, "AsyncTaskChain", make_fake_chain())
    async def test_free_ssu(self, client):
        response = client.delete("/ssu/vol")

        assert response.status_code == 200
        assert response.json()["msg"] == "Freed vol successfully."


class TestAttachAndDetachEndpoints:
    @pytest.mark.parametrize("src_eid", ["", VALID_EID, VALID_EID.upper()])
    @patch.object(
        ssu_app,
        "AsyncTaskChain",
        make_fake_chain({SSU_SPACE_ATTACH_RESULT_CONTEXT_KEY: ["/dev/nvme0n1"]}),
    )
    async def test_attach_accepts_urma_src_eid(self, src_eid, client):
        response = client.post("/ssu/attach", json={"name": "vol", "src_eid": src_eid})

        assert response.status_code == 200
        assert response.json() == {"dev_paths": ["/dev/nvme0n1"]}

    @pytest.mark.parametrize("src_eid", ["", VALID_EID, VALID_EID.upper()])
    @patch.object(ssu_app, "AsyncTaskChain", make_fake_chain())
    async def test_detach_accepts_urma_src_eid(self, src_eid, client):
        response = client.post("/ssu/detach", json={"name": "vol", "src_eid": src_eid})

        assert response.status_code == 200
        assert response.json()["msg"] == "Detach SSU storage space successfully"

    @pytest.mark.parametrize("src_eid", ["0x0000", "be10:0123:4567:003f:89ab:cdef:0123:456"])
    async def test_attach_and_detach_reject_invalid_src_eid(self, src_eid, client):
        for path in ("/ssu/attach", "/ssu/detach"):
            response = client.post(path, json={"name": "vol", "src_eid": src_eid})

            assert response.status_code == 422
