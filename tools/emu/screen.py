# Lets the display library of this build tell the emulator what it sends, see EmuSpi() in tuner.cpp
Import("env")
import glob, os, re
folder = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"), "TFT_eSPI", "Processors")
chip = "_S3" if env.BoardConfig().get("build.mcu") == "esp32s3" else ""
for name in ("TFT_eSPI_ESP32%s.h" % chip, "TFT_eSPI_ESP32%s.c" % chip):
    path = os.path.join(folder, name)
    text = open(path, encoding="utf8").read()
    new = re.sub(r"\*_spi_cmd\s*= SPI_USR|SET_PERI_REG_MASK\(SPI_CMD_REG\(SPI_PORT\), SPI_USR\)", "EmuSpi()", text)
    if chip:                                                                    # The S3 of the emulator has no SPI for the display: its registers are plain memory
        new = re.sub(r"\*_spi_cmd\s*= SPI_UPDATE|SET_PERI_REG_MASK\(SPI_CMD_REG\(SPI_PORT\), SPI_UPDATE\)", "(void)0", new)
        if "EmuRegs" not in new: new = re.sub(r'(#include "soc/spi_reg.h".*\n)', r"\1#undef REG_SPI_BASE\n#define REG_SPI_BASE(i) ((uint32_t)EmuRegs)\nextern uint32_t EmuRegs[64];\n", new)
    new = re.sub(r"(#define DC_([CD]) )(?!EmuCommand)(GPIO[^\\\n]*?)(//.*)?$", lambda m: f"{m[1]}EmuCommand = {int(m[2] == 'C')}; {m[3]}", new, flags=re.M)
    if name.endswith(".h") and "int EmuCommand;" not in new: new = 'extern "C" void EmuSpi();\nextern int EmuCommand;\n' + new
    if new != text: open(path, "w", encoding="utf8", newline="\n").write(new)
