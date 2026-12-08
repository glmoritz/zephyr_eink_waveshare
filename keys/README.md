# MCUboot signing key

`mcuboot-ecdsa-p256.pem` (not in git) signs every application image. Its public
half is compiled into MCUboot, which is flashed once over USB and never updated
over the air, so **this key is fixed for the life of every unit flashed with it**.

- Lose it: no unit can take an OTA update again (USB reflash only).
- Leak it: anyone can sign firmware those units will boot.

## Where it is

| Copy | Location |
|---|---|
| Working copy | `projects/hello_eink/keys/mcuboot-ecdsa-p256.pem`. On the dev host that is `/home/guilherme/00_tmp/zephyr/introduction-to-zephyr/workspace/projects/hello_eink/keys/mcuboot-ecdsa-p256.pem`; in the build container, `/workspace/projects/hello_eink/keys/mcuboot-ecdsa-p256.pem`. Mode 600. |
| **Backup** | Guilherme's personal KeePass, entry **"Key firmware LLSS"** |

## Setting up a new checkout or build machine

**Restore the key from the KeePass entry**: save it as
`keys/mcuboot-ecdsa-p256.pem` and `chmod 600` it. Do **not** generate a new
one. A build signed with a different key is refused by every unit already
flashed: MCUboot rejects it, and the units keep running their old image.

Check you have the right key: the public key MCUboot embeds must match.

    python /opt/toolchains/bootloader/mcuboot/scripts/imgtool.py getpub \
        -k keys/mcuboot-ecdsa-p256.pem | sha256sum

Expected: `b846a93c20ce88f2a3ef388192a3e3539e83d356a0b957d13e65294047656559`.

Generate a key only for a new product line whose units will all be flashed
fresh. Store it in KeePass before flashing a single unit:

    python /opt/toolchains/bootloader/mcuboot/scripts/imgtool.py keygen \
        -k keys/mcuboot-ecdsa-p256.pem -t ecdsa-p256
