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
import logging
import logging.handlers
import os
import re
import sys
import zipfile
from contextvars import ContextVar

from ub_device_manager.common.config import CONFIG, parse_size

REQUEST_ID_VAR = ContextVar("request_id", default="")
LOG_PATH = "/var/log/ub_device_manager/ub_device_manager.log"
LOG_FORMAT = (
    "%(asctime)s | %(levelname)-8s | %(request_id)s | "
    "%(name)s:%(funcName)s:%(lineno)d - %(message)s"
)
DATE_FORMAT = "%Y-%m-%d %H:%M:%S"
DEFAULT_MAX_FILE_SIZE = 10 * 1024 * 1024
DEFAULT_MAX_FILE_COUNT = 10

# Matches C0/C1 control characters (including \r, \n, etc.) to prevent log injection
CONTROL_CHAR_PATTERN = re.compile(r"[\x00-\x1f\x7f-\x9f]")


def sanitize_log_message(message):
    """Remove control characters such as newlines and carriage returns to prevent log injection."""
    if not isinstance(message, str):
        message = str(message)
    return CONTROL_CHAR_PATTERN.sub("", message)


def request_id_filter(record):
    """Attach the request ID and sanitize the message of a standard logging record."""
    if record.name == "logging" and record.funcName == "callHandlers":
        return False
    req_id = REQUEST_ID_VAR.get()
    record.request_id = req_id if req_id else "-"
    # Format the arguments first so control characters in arguments are removed as well.
    record.msg = sanitize_log_message(record.getMessage())
    record.args = ()
    return True


class RequestIdFilter(logging.Filter):
    """Standard logging filter backed by :func:`request_id_filter`."""

    def filter(self, record):
        return request_id_filter(record)


class CompressingRotatingFileHandler(logging.handlers.RotatingFileHandler):
    """Rotating file handler that stores compressed backups and keeps a fixed count."""

    def _open(self):
        log_dir = os.path.dirname(self.baseFilename)
        if log_dir:
            os.makedirs(log_dir, exist_ok=True)
        return super()._open()

    def doRollover(self):
        if self.stream:
            self.stream.close()
            self.stream = None

        if self.backupCount > 0:
            for index in range(self.backupCount - 1, 0, -1):
                source = f"{self.baseFilename}.{index}.zip"
                target = f"{self.baseFilename}.{index + 1}.zip"
                if os.path.exists(source):
                    os.replace(source, target)
            if os.path.exists(self.baseFilename):
                archive_path = f"{self.baseFilename}.1.zip"
                with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED) as archive:
                    archive.write(self.baseFilename, arcname=os.path.basename(self.baseFilename))
                os.remove(self.baseFilename)
        elif os.path.exists(self.baseFilename):
            os.remove(self.baseFilename)

        if not self.delay:
            self.stream = self._open()


def _suppress_uvicorn_logger(logger):
    logger.disabled = True
    logger.propagate = False
    for handler in logger.handlers[:]:
        logger.removeHandler(handler)
        handler.close()


def setup_logging():
    log_config = CONFIG.get("log", {})
    log_level = log_config.get("level", "INFO")
    max_file_size = parse_size(
        log_config.get("max_file_size", "10 MB"),
        default=DEFAULT_MAX_FILE_SIZE,
    )
    try:
        max_file_count = max(0, int(log_config.get("max_file_count", DEFAULT_MAX_FILE_COUNT)))
    except (TypeError, ValueError):
        max_file_count = DEFAULT_MAX_FILE_COUNT

    formatter = logging.Formatter(LOG_FORMAT, datefmt=DATE_FORMAT)
    root_logger = logging.getLogger()
    for handler in root_logger.handlers[:]:
        root_logger.removeHandler(handler)
        handler.close()
    root_logger.setLevel(log_level)

    file_handler = CompressingRotatingFileHandler(
        LOG_PATH,
        maxBytes=max_file_size,
        backupCount=max_file_count,
        encoding="utf-8",
        delay=True,
    )
    file_handler.setLevel(log_level)
    file_handler.setFormatter(formatter)
    file_handler.addFilter(RequestIdFilter())
    root_logger.addHandler(file_handler)

    if log_config.get("stdout", False):
        stdout_handler = logging.StreamHandler(sys.stdout)
        stdout_handler.setLevel(log_level)
        stdout_handler.setFormatter(formatter)
        stdout_handler.addFilter(RequestIdFilter())
        root_logger.addHandler(stdout_handler)

    # Suppress Uvicorn logs, including its access and error loggers.
    for name in ("uvicorn", "uvicorn.error", "uvicorn.access"):
        _suppress_uvicorn_logger(logging.getLogger(name))

    for name in list(logging.root.manager.loggerDict.keys()):
        if name.startswith("uvicorn"):
            _suppress_uvicorn_logger(logging.getLogger(name))
        elif name.startswith("fastapi"):
            # Let FastAPI logs propagate to the root logger so they use the same format and sinks.
            child_logger = logging.getLogger(name)
            for handler in child_logger.handlers[:]:
                child_logger.removeHandler(handler)
                handler.close()
            child_logger.propagate = True
