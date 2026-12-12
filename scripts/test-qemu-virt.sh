#!/bin/sh
# Boot the virt regression image. Supply --log PATH to retain the serial trace.
exec python3 "$(dirname "$0")/test-qemu.py" virt "$@"
