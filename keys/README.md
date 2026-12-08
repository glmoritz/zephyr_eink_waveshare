# MCUboot signing key

`mcuboot-ecdsa-p256.pem` (not in git) signs every application image. Its public
half is compiled into MCUboot, which is flashed once over USB and never updated
over the air, so **this key is fixed for the life of every unit flashed with it**.

- Lose it: no unit can take an OTA update again (USB reflash only).
- Leak it: anyone can sign firmware those units will boot.

Back it up somewhere other than this machine. To create one for a fresh setup:

    python /opt/toolchains/bootloader/mcuboot/scripts/imgtool.py keygen \
        -k keys/mcuboot-ecdsa-p256.pem -t ecdsa-p256
