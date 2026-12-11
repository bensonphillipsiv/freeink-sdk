#!/usr/bin/env python3
"""Compile the SSD1683 driver and the display facade as a Glyph build and check
their byte sequences, in single- and dual-buffer modes."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
LIB = HERE.parents[1]
with tempfile.TemporaryDirectory(prefix="freeink-ssd1683-test-") as directory:
    root = Path(directory)
    for folder in ("src/driver", "src/bus", "src/lut", "include"):
        (root / folder).mkdir(parents=True, exist_ok=True)
    for ext in ("h", "cpp"):
        shutil.copy2(LIB / f"src/driver/Ssd1683Driver.{ext}", root / f"src/driver/Ssd1683Driver.{ext}")
    shutil.copy2(LIB / "src/driver/PanelDriver.h", root / "src/driver/PanelDriver.h")
    shutil.copy2(LIB / "src/lut/Ssd1683Luts.h", root / "src/lut/Ssd1683Luts.h")
    shutil.copy2(LIB / "include/GrayscaleCapabilities.h", root / "include/GrayscaleCapabilities.h")
    for name in ("Arduino.h", "SPI.h", "esp_heap_caps.h"):
        shutil.copy2(HERE / "pro_stubs" / name, root / name)
    shutil.copy2(HERE / "pro_stubs/EpdBus.h", root / "src/bus/EpdBus.h")
    board = (HERE / "pro_stubs/BoardConfig.h").read_text()
    for old, new in (
        ("MetalioEInk4 };", "MetalioEInk4, Glyph };"),
        ("enum class DisplayController { SSD1677, UC8179, UC8279 };",
         "enum class DisplayController { SSD1677, UC8179, UC8279, SSD1683 };"),
        ("displayWidth=800, displayHeight=480;", "displayWidth=400, displayHeight=300;"),
        ("displaySpiHz=10000000;", "displaySpiHz=4000000;"),
        ("Board board=Board::XteinkX4Pro;", "Board board=Board::Glyph;"),
        ("displayController=DisplayController::SSD1677;", "displayController=DisplayController::SSD1683;"),
    ):
        assert old in board, old
        board = board.replace(old, new)
    (root / "BoardConfig.h").write_text(board)
    cxx = os.environ.get("CXX", "c++")
    defines = ["-DARDUINO=1", "-DFREEINK_DEVICE_GLYPH=1", "-DFREEINK_DRIVER_SSD1683=1"]
    # The facade is linked too: its Glyph driver selection must build with only
    # SSD1683 linked, and the grey pass is checked through it.
    shutil.copy2(LIB / "src/FreeInkDisplay.cpp", root / "src/FreeInkDisplay.cpp")
    shutil.copy2(LIB / "include/FreeInkDisplay.h", root / "include/FreeInkDisplay.h")
    for single in (False, True):
        exe = root / ("single" if single else "dual")
        mode = ["-DEINK_DISPLAY_SINGLE_BUFFER_MODE=1"] if single else []
        subprocess.run([cxx, "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function",
                        *defines, *mode, "-I" + str(root), "-I" + str(root / "include"),
                        str(HERE / "test_ssd1683.cpp"), str(root / "src/driver/Ssd1683Driver.cpp"),
                        str(root / "src/FreeInkDisplay.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
