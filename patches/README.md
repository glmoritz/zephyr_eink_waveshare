# Zephyr patches: moved

The Zephyr fixes this firmware needs are applied by the shared toolchain image,
not by hand: see `zephyr-patches/` in the
[zephyr_container](https://github.com/glmoritz/zephyr_container) repo (the
outer `/workspace` repo) and its `Dockerfile.moritz`.

They were kept here until 2026-12-08. Older notes (`NETBUF_LEAK_ADVENTURE.md`,
`HANDOFF_2026-07-06.md`) still refer to `patches/<name>.patch`; the files have
the same names there.
