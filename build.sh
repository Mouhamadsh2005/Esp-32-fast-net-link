#!/usr/bin/env bash
# يبني المشروع عبر ESP-IDF وينسخ ملفات الفلاشة الثلاثة إلى project/
set -e

if ! command -v idf.py >/dev/null 2>&1; then
    echo "خطأ: idf.py غير موجود في PATH."
    echo "ثبّت ESP-IDF أولاً ثم شغّل: . \$HOME/esp/esp-idf/export.sh  (أو export.bat على ويندوز)"
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

idf.py set-target esp32
idf.py build

mkdir -p project
cp build/bootloader/bootloader.bin         project/bootloader.bin
cp build/partition_table/partition-table.bin project/partition-table.bin
cp build/esp32_fast_router.bin             project/esp32_fast_router.bin

echo ""
echo "تم بنجاح. الملفات الثلاثة الآن في project/:"
ls -la project/*.bin

echo ""
echo "لفلاشة الشريحة مباشرة:"
echo "  esptool.py --chip esp32 --port /dev/ttyUSB0 --baud 460800 write_flash \\"
echo "    0x1000  project/bootloader.bin \\"
echo "    0x8000  project/partition-table.bin \\"
echo "    0x10000 project/esp32_fast_router.bin"
echo ""
echo "أو ببساطة: idf.py -p /dev/ttyUSB0 flash monitor"
