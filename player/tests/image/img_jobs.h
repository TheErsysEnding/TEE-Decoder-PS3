/* img_jobs.h - leaf 2.6's tests: the decodes of the RPCS3 run (ps3/image_ps3.c, on the PPU) and of img_test's md5
   mode (on the Mac), one list for both so that rpcs3_image.sh can compare them line by line: every decode's outcome,
   size and MD5 of its RGBA must be the same (the module is integer code: JPEG as well as the lossless formats).
   Box 0 x 0: the full size (16384 x 16384). The pictures are mkimages.sh's; the run limits the pixels to the proposed
   MP_IMAGE_MAX_PIXELS (IMG_JOBS_MAX_PIXELS) and keeps the budget (IMG_BUDGET_BYTES). */
#ifndef IMG_JOBS_H
#define IMG_JOBS_H

#define IMG_JOBS_MAX_PIXELS (64LL * 1000 * 1000)

typedef struct {
	const char *name;
	int bw, bh;
	int kind;                            /* 0 a picture to decode, 1 a big one (memory and time), 2 refused */
} img_job;

#define SMALL(n) { n, 0, 0, 0 }, { n, 256, 256, 0 }, { n, 97, 333, 0 }
#define HD(n) { n, 0, 0, 0 }, { n, 256, 256, 0 }
#define BIG(n) { n, 1920, 1080, 1 }, { n, 256, 256, 1 }
#define REFUSED(n) { n, 256, 256, 2 }

static const img_job img_jobs[] = {
	/* PNG, BMP, GIF */
	SMALL("chart_17x13.png"), SMALL("chart_333x201.png"), SMALL("png_rgb_filters_640x480.png"),
	SMALL("png_rgba_640x480.png"), SMALL("png_pal_640x480.png"), SMALL("png_paltrns_640x480.png"),
	SMALL("png_gray_640x480.png"), SMALL("png_graya_333x201.png"), SMALL("png_rgb16_333x201.png"),
	SMALL("png_rgba16_333x201.png"), SMALL("png_gray16_333x201.png"), SMALL("png_gray1_333x201.png"),
	SMALL("png_gray2_333x201.png"), SMALL("png_gray4_333x201.png"), SMALL("png_interlace_rgb_640x480.png"),
	SMALL("png_interlace_rgba_333x201.png"), SMALL("png_interlace_pal_333x201.png"), SMALL("png_idat4k_640x480.png"),
	SMALL("png_ztxt_640x480.png"), SMALL("bmp24_640x480.bmp"), SMALL("bmp24td_333x201.bmp"),
	SMALL("bmp32_640x480.bmp"), SMALL("bmp8_640x480.bmp"), SMALL("bmp16_333x201.bmp"), SMALL("gif_640x480.gif"),
	SMALL("gif_alpha_333x201.gif"), SMALL("gif_anim_320x240.gif"),
	HD("chart_1920x1080.png"), HD("png_rgba_1920x1080.png"), HD("png_mixed_1920x1080.png"),
	HD("bmp24_1920x1080.bmp"),
	/* JPEG */
	SMALL("jpeg420_17x13.jpg"), SMALL("jpeg420_333x201.jpg"), SMALL("jpeg420_640x480.jpg"),
	SMALL("jpeg444_640x480.jpg"), SMALL("jpeg444c_640x480.jpg"), SMALL("jpeg422_640x480.jpg"),
	SMALL("jpeg440_333x201.jpg"), SMALL("jpeg411_333x201.jpg"), SMALL("jpeggray_640x480.jpg"),
	SMALL("jpegrgb_333x201.jpg"), SMALL("jpegprog420_640x480.jpg"), SMALL("jpegprog444_640x480.jpg"),
	SMALL("jpegrst_640x480.jpg"), SMALL("jpeg_bigapp_640x480.jpg"), SMALL("exif_o1_II.jpg"), SMALL("exif_o2_II.jpg"),
	SMALL("exif_o3_II.jpg"), SMALL("exif_o4_II.jpg"), SMALL("exif_o5_II.jpg"), SMALL("exif_o6_II.jpg"),
	SMALL("exif_o7_II.jpg"), SMALL("exif_o8_II.jpg"), SMALL("exif_o6_MM.jpg"), SMALL("exif_o8_MM.jpg"),
	SMALL("exif_o6_afterjfif.jpg"), SMALL("exif_bad_badorder.jpg"),
	HD("jpeg420_1920x1080.jpg"), HD("jpeg444_1920x1080.jpg"), HD("jpeggray_1920x1080.jpg"),
	/* big: memory and time */
	BIG("photo_12mp.jpg"), BIG("photo_12mp_o6.jpg"), BIG("jpeg420_4000x3000.jpg"), BIG("jpeg444_4000x3000.jpg"),
	BIG("jpegprog420_4000x3000.jpg"), BIG("chart_4000x3000.png"), BIG("png_rgba_4000x3000.png"),
	BIG("jpeg420_6000x4000.jpg"), BIG("jpegprog420_6000x4000.jpg"), BIG("jpeg420_8000x8000.jpg"),
	/* refused, each with its reason */
	REFUSED("zero.jpg"), REFUSED("text.jpg"), REFUSED("trunc50.jpg"), REFUSED("trunc_hdr.jpg"),
	REFUSED("trunc60.png"), REFUSED("huge20000.jpg"), REFUSED("big16000.jpg"), REFUSED("pngbig16000.png"),
	REFUSED("pngbomb.png"), REFUSED("pngidatlie.png"), REFUSED("arith.jpg"), REFUSED("lossless.jpg"),
	REFUSED("jpeg12.jpg"), REFUSED("tiff.tif"), REFUSED("fake.webp"), REFUSED("fake.heic"), REFUSED("fake.avif"),
	REFUSED("chart_6000x4000.png"), REFUSED("jpeg444_8000x8000.jpg"), REFUSED("jpegprog420_8000x8000.jpg"),
	REFUSED("jpeg420_9000x9000.jpg"),
	/* damaged: either way, never a crash (the outcome must still be the Mac's) */
	{ "corrupt.jpg", 256, 256, 0 }, { "corrupt.png", 256, 256, 0 }, { "trunc50.gif", 256, 256, 0 },
	{ "trunc50.bmp", 256, 256, 0 },
};

#define IMG_JOBS ((int)(sizeof(img_jobs) / sizeof(img_jobs[0])))

#undef SMALL
#undef HD
#undef BIG
#undef REFUSED

#endif
