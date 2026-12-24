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
"""Unit tests for :mod:`ub_device_manager.common.logger`."""
import logging
import zipfile
from unittest.mock import patch

import pytest

from ub_device_manager.common import logger as log_module


def make_record(message="hello", args=(), name="app", function="run", level=logging.INFO):
    return logging.LogRecord(name, level, __file__, 1, message, args, None, function)


@pytest.fixture
def restore_logging_state():
    """Save and restore the global logging configuration changed by setup_logging()."""
    manager = logging.root.manager
    root_logger = logging.getLogger()
    root_handlers = list(root_logger.handlers)
    root_level = root_logger.level
    logger_states = {}
    for name, value in list(manager.loggerDict.items()):
        if isinstance(value, logging.Logger):
            logger_states[name] = (
                list(value.handlers),
                value.level,
                value.propagate,
                value.disabled,
            )

    try:
        yield
    finally:
        all_loggers = [root_logger] + [
            value for value in list(manager.loggerDict.values()) if isinstance(value, logging.Logger)
        ]
        for value in all_loggers:
            for handler in value.handlers[:]:
                value.removeHandler(handler)
                handler.close()

        for name, value in list(manager.loggerDict.items()):
            if not isinstance(value, logging.Logger):
                continue
            state = logger_states.get(name)
            if state is None:
                value.setLevel(logging.NOTSET)
                value.propagate = True
                value.disabled = False
                continue
            handlers, level, propagate, disabled = state
            for handler in handlers:
                value.addHandler(handler)
            value.setLevel(level)
            value.propagate = propagate
            value.disabled = disabled

        for handler in root_handlers:
            root_logger.addHandler(handler)
        root_logger.setLevel(root_level)


class TestSanitizeLogMessage:
    async def test_control_characters_are_removed(self):
        assert log_module.sanitize_log_message("a\nb\r\tc\x00") == "abc"

    async def test_non_string_input_is_converted(self):
        assert log_module.sanitize_log_message(123) == "123"

    async def test_plain_text_is_unchanged(self):
        assert log_module.sanitize_log_message("hello world") == "hello world"

    async def test_unicode_c1_control_characters_are_removed(self):
        assert log_module.sanitize_log_message("x\x85y") == "xy"


class TestRequestIdFilter:
    async def test_missing_request_id_is_rendered_as_dash(self):
        token = log_module.REQUEST_ID_VAR.set("")
        try:
            record = make_record()
            assert log_module.request_id_filter(record) is True
            assert record.request_id == "-"
            assert record.getMessage() == "hello"
        finally:
            log_module.REQUEST_ID_VAR.reset(token)

    async def test_present_request_id_is_propagated(self):
        token = log_module.REQUEST_ID_VAR.set("req-123")
        try:
            record = make_record()
            assert log_module.request_id_filter(record) is True
            assert record.request_id == "req-123"
        finally:
            log_module.REQUEST_ID_VAR.reset(token)

    async def test_message_is_sanitized(self):
        record = make_record(message="line1\nFAKE LOG")
        log_module.request_id_filter(record)

        assert record.msg == "line1FAKE LOG"
        assert record.getMessage() == "line1FAKE LOG"

    async def test_arguments_are_formatted_and_sanitized(self):
        record = make_record(message="value=%s", args=("line1\nFAKE",))
        log_module.request_id_filter(record)

        assert record.msg == "value=line1FAKE"
        assert record.args == ()
        assert record.getMessage() == "value=line1FAKE"

    async def test_logging_callhandlers_records_are_dropped(self):
        record = make_record(name="logging", function="callHandlers")

        assert log_module.request_id_filter(record) is False

    async def test_filter_subclass_delegates_to_function(self):
        token = log_module.REQUEST_ID_VAR.set("req-456")
        try:
            record = make_record()
            assert log_module.RequestIdFilter().filter(record) is True
            assert record.request_id == "req-456"
        finally:
            log_module.REQUEST_ID_VAR.reset(token)


class TestSetupLogging:
    @patch.object(
        log_module,
        "CONFIG",
        {"log": {"level": "DEBUG", "stdout": True, "max_file_size": "1 MB", "max_file_count": 3}},
    )
    def test_setup_logging_configures_handlers(self, tmp_path, monkeypatch, restore_logging_state):
        log_path = tmp_path / "ub_device_manager.log"
        monkeypatch.setattr(log_module, "LOG_PATH", str(log_path))
        log_module.setup_logging()

        root_logger = logging.getLogger()
        assert root_logger.level == logging.DEBUG
        assert len(root_logger.handlers) == 2

        file_handler = root_logger.handlers[0]
        assert isinstance(file_handler, log_module.CompressingRotatingFileHandler)
        assert file_handler.baseFilename == str(log_path)
        assert file_handler.maxBytes == 1024 * 1024
        assert file_handler.backupCount == 3
        assert file_handler.formatter._fmt == log_module.LOG_FORMAT
        assert any(isinstance(item, log_module.RequestIdFilter) for item in file_handler.filters)

        stdout_handler = root_logger.handlers[1]
        assert isinstance(stdout_handler, logging.StreamHandler)
        assert stdout_handler.level == logging.DEBUG
        assert stdout_handler.formatter._fmt == log_module.LOG_FORMAT
        assert logging.getLogger("uvicorn.error").disabled is True

    @patch.object(log_module, "CONFIG", {"log": {"stdout": False}})
    def test_setup_logging_without_stdout_only_adds_the_file_handler(self, restore_logging_state):
        log_module.setup_logging()

        root_logger = logging.getLogger()
        assert len(root_logger.handlers) == 1
        assert isinstance(root_logger.handlers[0], log_module.CompressingRotatingFileHandler)

    @patch.object(log_module, "CONFIG", {"log": {"stdout": False, "max_file_count": "invalid"}})
    def test_invalid_max_file_count_uses_default(self, restore_logging_state):
        log_module.setup_logging()

        file_handler = logging.getLogger().handlers[0]
        assert file_handler.backupCount == log_module.DEFAULT_MAX_FILE_COUNT

    @patch.object(log_module, "CONFIG", {"log": {"stdout": False}})
    def test_uvicorn_loggers_are_suppressed(self, restore_logging_state):
        uvicorn_logger = logging.getLogger("uvicorn.access")
        uvicorn_logger.addHandler(logging.StreamHandler())
        uvicorn_logger.propagate = True

        log_module.setup_logging()

        for name in ("uvicorn", "uvicorn.error", "uvicorn.access"):
            suppressed = logging.getLogger(name)
            assert suppressed.disabled is True
            assert suppressed.handlers == []
            assert suppressed.propagate is False

    @patch.object(log_module, "CONFIG", {"log": {"stdout": False}})
    def test_fastapi_handlers_are_removed_to_use_root_logger(self, restore_logging_state):
        fastapi_logger = logging.getLogger("fastapi")
        fastapi_logger.addHandler(logging.StreamHandler())
        fastapi_logger.propagate = False

        log_module.setup_logging()

        assert fastapi_logger.handlers == []
        assert fastapi_logger.propagate is True


class TestCompressingRotatingFileHandler:
    @staticmethod
    def _make_handler(path, **kwargs):
        handler = log_module.CompressingRotatingFileHandler(
            str(path),
            encoding="utf-8",
            delay=kwargs.pop("delay", False),
            **kwargs,
        )
        handler.setFormatter(logging.Formatter("%(message)s"))
        return handler

    def test_rollover_creates_zip_backup(self, tmp_path):
        log_file = tmp_path / "app.log"
        handler = self._make_handler(log_file, maxBytes=1, backupCount=2)
        try:
            handler.handle(make_record("first"))
            handler.handle(make_record("second"))
        finally:
            handler.close()

        assert log_file.read_text(encoding="utf-8") == "second\n"
        archive = tmp_path / "app.log.1.zip"
        assert archive.exists()
        with zipfile.ZipFile(archive) as zip_file:
            assert zip_file.namelist() == ["app.log"]
            content = zip_file.read("app.log").decode("utf-8").replace("\r\n", "\n")
            assert content == "first\n"

    def test_backup_count_limits_archives(self, tmp_path):
        log_file = tmp_path / "app.log"
        handler = self._make_handler(log_file, maxBytes=1, backupCount=2)
        try:
            for message in ("one", "two", "three"):
                handler.handle(make_record(message))
        finally:
            handler.close()

        assert log_file.read_text(encoding="utf-8") == "three\n"
        with zipfile.ZipFile(tmp_path / "app.log.1.zip") as zip_file:
            content = zip_file.read("app.log").decode("utf-8").replace("\r\n", "\n")
            assert content == "two\n"
        with zipfile.ZipFile(tmp_path / "app.log.2.zip") as zip_file:
            content = zip_file.read("app.log").decode("utf-8").replace("\r\n", "\n")
            assert content == "one\n"
        assert not (tmp_path / "app.log.3.zip").exists()

    def test_zero_backup_count_deletes_old_log(self, tmp_path):
        log_file = tmp_path / "app.log"
        handler = self._make_handler(log_file, maxBytes=1, backupCount=0)
        try:
            handler.handle(make_record("first"))
            handler.handle(make_record("second"))
        finally:
            handler.close()

        assert log_file.read_text(encoding="utf-8") == "second\n"
        assert list(tmp_path.glob("*.zip")) == []

    def test_lazy_open_creates_missing_directory(self, tmp_path):
        log_file = tmp_path / "logs" / "app.log"
        handler = self._make_handler(log_file, maxBytes=10, backupCount=1, delay=True)
        try:
            handler.handle(make_record("hello"))
        finally:
            handler.close()

        assert log_file.exists()
        assert log_file.read_text(encoding="utf-8") == "hello\n"


@pytest.mark.parametrize("value", ["a\nb", "a\rb", "a\x00b", "a\x1fb"])
def test_sanitize_log_message_removes_each_control_character(value):
    assert "\n" not in log_module.sanitize_log_message(value)
