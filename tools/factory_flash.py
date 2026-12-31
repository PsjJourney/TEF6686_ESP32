"""Both project layouts use a factory app; 0xe000 belongs to NVS, not OTA data."""

Import("env")

env.Replace(FLASH_EXTRA_IMAGES=[
    (offset, image) for offset, image in env.get("FLASH_EXTRA_IMAGES", [])
    if not str(image).replace("\\", "/").endswith("/boot_app0.bin")
])
