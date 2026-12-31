"""Sauvegarde, flash et retour arriere de la DP-666. Radio allumee en maintenant BOOT.

    python tools/dp666.py sauver COM5      copie toute la memoire (reglages, stations, carnet, firmware)
    python tools/dp666.py flasher COM5     refuse sans une sauvegarde valide de CETTE radio
    python tools/dp666.py tout COM5        sauver puis flasher, sans rallumer la radio
    python tools/dp666.py restaurer COM5   remet la radio exactement comme a la sauvegarde
    ... COM5 reprise                       apres un essai rate, sans rallumer la radio
    python tools/dp666.py maj COM5         nouveau firmware SANS le bouton BOOT, radio allumee normalement
    python tools/dp666.py maj-essai COM5   la meme chose a blanc : verifie la liaison, n'ecrit rien
    python tools/dp666.py maj PORT --env dp666 --backup PATH.bin
        PATH.json must contain the backup's mac and sha256. maj-essai needs no backup.
    python tools/dp666.py test             verifie les controles, sans radio
"""
import hashlib
import argparse
import json
import struct
import sys
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SAVES = ROOT.parent / "sauvegardes"            # hors du depot : contient le mot de passe Wi-Fi
BUILD = ROOT / ".pio" / "build" / "esp32"          # la variante installee sur cette radio (sauvegarde du 26/12/2026)
OFFICIAL = ROOT.parent / "officiel-v3.0.0" / "TEF6686_ESP32_release_v3.0.0"
SIZE = 4 * 1024 * 1024
APP_MAX = 0x3B0000


class Radio:
    """Une seule connexion pour tout : sans ligne de reset, il faudrait rallumer la radio en BOOT a chaque fois."""

    def __init__(self, port, resume=False):
        from esptool.cmds import attach_flash, detect_chip, run_stub
        try:
            if resume:
                raise RuntimeError("reprise demandee")
            self.esp = detect_chip(port, 115200, "default-reset")
            self.esp = run_stub(self.esp)
            self.esp.change_baud(921600)
        except Exception as error:
            # Programme de flash encore en marche apres un essai precedent
            print(f"  ({error}) ; reprise de la connexion precedente...")
            from esptool.targets import ESP32ROM
            try:
                rom = ESP32ROM(port, 921600)
                rom.connect("no-reset-no-sync")
                rom.flush_input()
                self.esp = rom.STUB_CLASS(rom)
                self.unblock(0x10000)
                self.esp.read_reg(0x3FF00050)
            except Exception:
                raise SystemExit("Radio injoignable. Eteins-la, rallume-la en maintenant BOOT, puis relance.")
        if self.esp.CHIP_NAME != "ESP32":
            raise SystemExit(f"Ce n'est pas une DP-666 : {self.esp.CHIP_NAME}")
        attach_flash(self.esp)
        self.mac = ":".join(f"{b:02x}" for b in self.esp.read_mac())

    def read(self):
        """Par blocs verifies : le CH340 perd parfois des octets."""
        data, block, failures = b"", 0x8000, 0
        while len(data) < SIZE:
            try:
                part = self.esp.read_flash(len(data), block)
                if self.md5(len(data), block) == hashlib.md5(part).hexdigest():
                    data += part
                    if len(data) % 0x80000 == 0:
                        print(f"  {len(data) // 1024} / {SIZE // 1024} Ko", flush=True)
                    continue
            except Exception as error:
                print(f"  bloc {len(data):#x} : {error}", flush=True)
            failures += 1
            if failures > 20:
                raise SystemExit("Trop d'erreurs de lecture : change de cable ou de prise USB. Rien n'a ete modifie.")
            self.unblock(block)
        return data

    def unblock(self, block):
        """Un octet perdu : la radio attend encore l'accuse de reception de la lecture coupee."""
        port = self.esp._port
        for received in (block // 2, block, block, SIZE):
            self.esp.write(struct.pack("<I", received))
            time.sleep(0.6)
            port.reset_input_buffer()
        self.esp.flush_input()

    def md5(self, address, size):
        return self.esp.flash_md5sum(address, size)

    def write(self, parts):
        """Ecrit puis relit la somme de chaque morceau."""
        from esptool.cmds import write_flash
        self.esp.change_baud(460800)                # plus lent que l'officiel, mais sans octet perdu
        write_flash(self.esp, [(a, str(f)) for a, f in parts])
        for a, f in parts:
            data = Path(f).read_bytes()
            data += b"\xff" * (-len(data) % 4)
            if self.md5(a, len(data)) != hashlib.md5(data).hexdigest():
                raise SystemExit(f"Verification ratee en {a:#x}. Ne debranche pas : relance la commande.")

    def start(self):
        """Redemarrage par le chien de garde, comme le flash.bat officiel."""
        for register, value in ((0x3FF480A4, 0x50D83AA1), (0x3FF48090, 300000), (0x3FF4808C, 0xC0007F00)):
            self.esp.write_reg(register, value)
        self.esp._port.close()


def check_image(data):
    """Une image complete de 4 Mo qui peut demarrer."""
    if len(data) != SIZE:
        return f"taille {len(data)}, attendu {SIZE}"
    if data[0x1000] != 0xE9 or data[0x8000:0x8002] != b"\xaa\x50":
        return "chargeur ou table des partitions absent"
    if data[0x10000] != 0xE9:
        return "firmware absent en 0x10000"
    return None


def find_save(address):
    for info in sorted(SAVES.glob("*.json"), reverse=True):
        meta, image = json.loads(info.read_text()), info.with_suffix(".bin")
        if meta["mac"] == address and image.exists():
            data = image.read_bytes()
            if hashlib.sha256(data).hexdigest() == meta["sha256"] and not check_image(data):
                return image
    return None


def check_firmware(data):
    if not data or data[0] != 0xE9:
        return "ce n'est pas un firmware ESP32"
    if len(data) > APP_MAX:
        return "firmware trop grand"
    return None


def save(radio):
    SAVES.mkdir(exist_ok=True)
    print("Lecture des 4 Mo, une minute environ...")
    data = radio.read()
    if problem := check_image(data):
        raise SystemExit(f"Sauvegarde INVALIDE ({problem}). Rien n'a ete modifie sur la radio.")
    if radio.md5(0, SIZE) != hashlib.md5(data).hexdigest():
        raise SystemExit("La copie differe de la radio. Rien n'a ete modifie.")
    image = SAVES / f"dp666_{time.strftime('%Y%m%d_%H%M%S')}.bin"
    image.write_bytes(data)
    image.with_suffix(".json").write_text(json.dumps({"mac": radio.mac, "sha256": hashlib.sha256(data).hexdigest()}))
    if not find_save(radio.mac):
        raise SystemExit("Sauvegarde mal ecrite sur le PC. Rien n'a ete modifie.")
    print(f"Sauvegarde verifiee : {image}")


def flash(radio):
    parts = [(0x1000, BUILD / "bootloader.bin"), (0x8000, BUILD / "partitions.bin"),
             (0xE000, OFFICIAL / "boot_app0.bin"), (0x10000, BUILD / "firmware.bin")]
    for _, f in parts:
        if not f.exists():
            raise SystemExit(f"Fichier absent : {f}")
    if parts[1][1].read_bytes() != (OFFICIAL / "esp32" / "partitions.bin").read_bytes():
        raise SystemExit("Table des partitions differente de l'officielle : flash refuse.")
    if problem := check_firmware(parts[3][1].read_bytes()):
        raise SystemExit(f"Flash refuse : {problem}.")
    image = find_save(radio.mac)
    if not image:
        raise SystemExit("Flash refuse : pas de sauvegarde valide de cette radio. Lance d'abord : sauver")
    print(f"Sauvegarde trouvee : {image.name}")
    radio.write(parts)
    print("Firmware ecrit et verifie.")


def sectors(data):
    """Morceaux de 4 Ko pour update.cpp : A5, numero, donnees, CRC32."""
    data += b"\xFF" * (-len(data) % 4096)
    return [b"\xA5" + struct.pack("<H", i) + data[i * 4096:(i + 1) * 4096] + struct.pack("<I", zlib.crc32(data[i * 4096:(i + 1) * 4096]))
            for i in range(len(data) // 4096)]


def update_backup(image, table_file):
    """Validate an explicit full backup and the layout before an app-only update."""
    from flash_layout import parse_table
    image = Path(image)
    data = image.read_bytes()
    meta = json.loads(image.with_suffix(".json").read_text())
    if not meta.get("mac") or hashlib.sha256(data).hexdigest() != meta.get("sha256"):
        raise ValueError("Backup metadata or SHA-256 does not match")
    if problem := check_image(data):
        raise ValueError(problem)
    if parse_table(data[0x8000:0x9000]) != parse_table(Path(table_file).read_bytes()):
        raise ValueError("Partition layout differs; USB update cannot migrate partitions")
    print(f"Verified backup: {image} (device {meta['mac']})", flush=True)


def update(port, check, firmware=None):
    """Met a jour sans le bouton BOOT : le firmware en place ecrit le nouveau."""
    import serial
    firmware = Path(firmware) if firmware else BUILD / "firmware.bin"
    data = firmware.read_bytes()
    if problem := check_firmware(data):
        raise SystemExit(f"Refuse : {problem}.")
    parts = sectors(data)
    print(f"Firmware: {firmware}\nBytes: {len(data)} SHA256: {hashlib.sha256(data).hexdigest()}", flush=True)
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.5
    s.dtr = s.rts = False                                    # sinon l'ESP32 redemarre
    s.write_timeout = 5
    try:
        s.open()
        answer, end = b"", time.monotonic() + 12
        s.write(f"\n~U{len(parts)},{int(check)}\n".encode())
        while b"~U ok" not in answer:
            answer = (answer + s.read(500))[-500:]
            if b"~U no" in answer or time.monotonic() > end:
                raise SystemExit("La radio refuse la mise a jour sans bouton. Rien n'a ete modifie.")
        print("USB updater ready; no BOOT/reset signals sent", flush=True)
        time.sleep(0.4)
        s.baudrate = 2000000
        s.reset_input_buffer()
        start = time.monotonic()
        # Le premier morceau en dernier : tant qu'il n'est pas change, rien ne semble fini
        for done, i in enumerate(list(range(1, len(parts))) + [0], 1):
            for attempt in range(8):
                # The updater polls the UART FIFO with interrupts disabled. Pace
                # USB bridge bursts so a complete 4 KB frame does not overrun it.
                for offset in range(0, len(parts[i]), 128):
                    s.write(parts[i][offset:offset + 128])
                    s.flush()
                    time.sleep(0.002)
                s.timeout = 3
                answer = s.read(1)
                if answer == b"K":
                    break
                print(f"Sector {i}: retry {attempt + 1}/8, reply={answer!r}", flush=True)
                time.sleep(0.05)
                s.reset_input_buffer()
            else:
                raise SystemExit(f"Arret au morceau {i} ({answer}). " + ("Rien n'a ete ecrit." if check else "Laisse la radio allumee et relance, ou passe par BOOT."))
            if done % 64 == 0 or done == len(parts):
                print(f"{done}/{len(parts)} sectors acknowledged", flush=True)
        s.write(b"\x5A")
        if s.read(1) != b"D":
            raise SystemExit("Final completion acknowledgement missing; update NOT confirmed")
        print(f"Complete: {len(parts)} sectors in {time.monotonic() - start:.1f}s; " +
              ("check only, nothing written" if check else "written and read back"), flush=True)
    finally:
        s.close()


def restore(radio):
    image = find_save(radio.mac)
    if not image:
        raise SystemExit("Aucune sauvegarde valide de cette radio.")
    print(f"Retour a : {image.name}")
    radio.write([(0, image)])
    print("Radio remise comme a la sauvegarde.")


def test():
    global SAVES
    import tempfile
    good = bytearray(b"\xff" * SIZE)
    good[0x1000] = good[0x10000] = 0xE9
    good[0x8000:0x8002] = b"\xaa\x50"
    assert check_image(good) is None and check_image(good[:-1]) and check_image(b"\xff" * SIZE)
    assert check_firmware(b"\xe9" * 10) is None and check_firmware(b"") and check_firmware(b"\xe9" * (APP_MAX + 1))
    parts = sectors(b"\xe9" * 5000)
    assert len(parts) == 2 and all(len(p) == 4103 for p in parts) and parts[1][3 + 904:-4] == b"\xff" * 3192
    with tempfile.TemporaryDirectory() as d:
        SAVES = Path(d)
        image = SAVES / "dp666_1.bin"
        image.write_bytes(good)
        image.with_suffix(".json").write_text(json.dumps({"mac": "aa", "sha256": hashlib.sha256(good).hexdigest()}))
        assert find_save("aa") == image and find_save("bb") is None      # une autre radio
        image.write_bytes(good[:-1] + b"\x00")
        assert find_save("aa") is None                                   # fichier abime
    print("Controles : OK")


if __name__ == "__main__":
    todo = {"sauver": [save], "flasher": [flash], "tout": [save, flash], "restaurer": [restore]}
    if sys.argv[1:] == ["test"]:
        test()
    elif len(sys.argv) >= 3 and sys.argv[1] in ("maj", "maj-essai"):
        parser = argparse.ArgumentParser(description="USB firmware update without BOOT")
        parser.add_argument("command", choices=("maj", "maj-essai"))
        parser.add_argument("port")
        parser.add_argument("--env", choices=("dp666", "esp32"), default="dp666")
        parser.add_argument("--backup", type=Path, help="Full 4 MB backup with matching .json metadata")
        args = parser.parse_args()
        build = ROOT / ".pio" / "build" / args.env
        if args.command == "maj":
            if args.backup is None:
                parser.error("maj requires --backup PATH.bin; use maj-essai for a check without writes")
            try:
                update_backup(args.backup, build / "partitions.bin")
            except (OSError, ValueError, KeyError) as error:
                raise SystemExit(f"Backup/layout check failed: {error}")
        update(args.port, args.command == "maj-essai", build / "firmware.bin")
    elif len(sys.argv) in (3, 4) and sys.argv[1] in todo:
        radio = Radio(sys.argv[2], sys.argv[3:] == ["reprise"])
        for step in todo[sys.argv[1]]:
            step(radio)
        radio.start()
        print("La radio redemarre.")
    else:
        raise SystemExit(__doc__)
