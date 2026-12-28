"""Check the interrupt path in a linked ESPHome or native Guition application ELF."""
import argparse
import shutil
import subprocess


def check_display_isrs(elf):
    objdump = shutil.which("riscv32-esp-elf-objdump") or "objdump"
    symbols = subprocess.check_output([objdump, "-tC", elf], text=True)
    sections = {}
    for line in symbols.splitlines():
        fields = line.split(maxsplit=5)
        if len(fields) == 6 and fields[2] == "F":
            sections[fields[5].split("(")[0]] = fields[3]

    required = {"mipi_dsi_dma_trans_done_cb", "mipi_dsi_bridge_isr_handler", "dw_gdma_channel_default_isr"}
    if "esphome::mipi_dsi::notify_trans_done" in sections:
        required.update({"esphome::mipi_dsi::notify_trans_done", "esphome::mipi_dsi::notify_frame_done",
                         "xQueueGiveFromISR"})
    else:
        required.update({"espframe::native::Display::frame_done_", "vTaskGenericNotifyGiveFromISR", "esp_timer_get_time"})

    # These helpers can be inlined or omitted depending on the build.
    required.update({"esphome::mipi_dsi::notify_refresh_ready", "espframe_dpi_armed_frame",
                     "dpi_linked_rearm_link"} & sections.keys())
    for name in sorted(required):
        section = sections.get(name, "missing")
        if section != ".iram0.text":
            raise SystemExit(f"{elf}: expected {name} in IRAM, got {section}")
    print(f"{elf}: display interrupt functions in IRAM")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", nargs="+", help="unstripped application ELF")
    for path in parser.parse_args().elf:
        check_display_isrs(path)
