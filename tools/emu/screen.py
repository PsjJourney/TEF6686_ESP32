# Lets the display library of this build tell the emulator what it sends, see EmuSpi() in tuner.cpp
Import("env")
import glob, os, re
folder = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"), "TFT_eSPI", "Processors")
for name in ("TFT_eSPI_ESP32.h", "TFT_eSPI_ESP32.c"):
    path = os.path.join(folder, name)
    text = open(path, encoding="utf8").read()
    new = re.sub(r"\*_spi_cmd\s*= SPI_USR|SET_PERI_REG_MASK\(SPI_CMD_REG\(SPI_PORT\), SPI_USR\)", "EmuSpi()", text)
    new = re.sub(r"(#define DC_([CD]) )(?!EmuCommand)(GPIO[^\\\n]*?)(//.*)?$", lambda m: f"{m[1]}EmuCommand = {int(m[2] == 'C')}; {m[3]}", new, flags=re.M)
    if name.endswith(".h") and "int EmuCommand;" not in new: new = 'extern "C" void EmuSpi();\nextern int EmuCommand;\n' + new
    if new != text: open(path, "w", encoding="utf8", newline="\n").write(new)
