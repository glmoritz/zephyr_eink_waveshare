/*
 * The screensaver's chessboard (CONFIG_LLSS_SAVER_BOARD): the part of the
 * shell's board that the window cuts out, drawn behind the clock. The bitmap
 * is src/saver_board.bin, written by scripts/saver_board.py.
 */
#include <stdint.h>

#include <lvgl.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#define BOARD_W             800
#define BOARD_H             480
#define BOARD_STRIDE        (BOARD_W / 8)
#define BOARD_PALETTE_BYTES (2U * sizeof(lv_color32_t))

static const uint8_t board_data[] __aligned(4) = {
#include "saver_board.bin.inc"
};

BUILD_ASSERT(sizeof(board_data) == (BOARD_PALETTE_BYTES + (BOARD_STRIDE * BOARD_H)),
	     "saver_board.bin is not an 800x480 I1 image");

const lv_image_dsc_t saver_board = {
	.header = {
		.magic = LV_IMAGE_HEADER_MAGIC,
		.cf = LV_COLOR_FORMAT_I1,
		.w = BOARD_W,
		.h = BOARD_H,
		.stride = BOARD_STRIDE,
	},
	.data_size = sizeof(board_data),
	.data = board_data,
};
