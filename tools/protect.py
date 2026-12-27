# See src/room.cpp and the end of the I2C part of src/audio.cpp
Import("env")
plain = env.BoardConfig().get("build.mcu", "esp32") == "esp32"
env.Append(LINKFLAGS=["-Wl,--wrap=" + f for f in
                      ["malloc", "calloc", "realloc", "esp_wifi_init"] + (["i2cWrite", "i2cRead", "i2cWriteReadNonStop", "i2cSetClock"] if plain else [])])

# Bluetooth (src/bt.cpp) needs 34 kB of the memory for code. There is room when the parts of the C library that Espressif keeps there for
# chips with PSRAM go to the flash, except what is used while the flash is written. Its own code comes last, in one piece: without
# Bluetooth BtBoot() gives that to the heap
import os, re
if plain:
    libs = os.path.join(env.PioPlatform().get_package_dir("framework-arduinoespressif32-libs"), "esp32", "ld", "sections.ld")
    text = open(libs, encoding="utf8").read()
    move = ("asctime asctime_r atoi atol close creat ctime ctime_r environ fclose fflush findfp fputwc fvwrite fwalk fwrite getenv_r gettzinfo gmtime "
            "gmtime_r lcltime lcltime_r makebuf mktime month_lengths open raise rand rand_r read refill rshift sbrk sccl srand stdio strcasestr "
            "strcoll strdup strdup_r strftime strlwr strndup strndup_r strptime strsep strtok_r strupr sysclose sysopen sysread syssbrk "
            "system systimes syswrite time timelocal tzcalc_limits tzlock tzset tzset_r tzvars ungetc wbuf wcrtomb wctomb_r wsetup").split()
    moved = []
    for name in move:
        line = "    *libc.a:libc_a-%s.*(.literal .literal.* .text .text.*)\n" % name
        if text.count(line) == 1:
            text = text.replace(line, "")
            moved.append(line)
    assert len(moved) > 50 and text.count("*(.iram1 .iram1.*)") == 1 and text.count("_iram_text_end = ABSOLUTE(.);") == 1, "sections.ld changed"
    text = text.replace("*(.iram1 .iram1.*)", "*(EXCLUDE_FILE(*libbtdm_app.a) .iram1 EXCLUDE_FILE(*libbtdm_app.a) .iram1.*)")
    end = re.search(r"\.iram0\.text :.*?\n  \} > iram0_0_seg", text, re.S).end() - len("  } > iram0_0_seg")
    text = text[:end] + "    . = ALIGN(16);\n    _bt_iram_start = ABSOLUTE(.);\n    *libbtdm_app.a:(.iram1 .iram1.*)\n    . = ALIGN(16);\n    _bt_iram_end = ABSOLUTE(.);\n" + text[end:]
    start = re.search(r"\.flash\.text :\s*\{\s*\n", text).end()
    text = text[:start] + "".join(moved) + text[start:]
    where = os.path.join(env.subst("$BUILD_DIR"), "ld")
    os.makedirs(where, exist_ok=True)
    open(os.path.join(where, "sections.ld"), "w", encoding="utf8", newline="\n").write(text)
    env.Prepend(LIBPATH=[where])
