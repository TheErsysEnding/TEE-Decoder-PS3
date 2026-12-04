# player/tests/image/Makefile - the gates of leaf 2.6 (pictures, player/src/image):
#   sh player/tools/media/mkimages.sh        G1: the test pictures                          -> IMAGE MEDIA OK
#   make -s -C player/tests/image check      G2: the module on the Mac (run_mac.sh)         -> IMAGE MAC OK
#   sh player/tests/image/ps3_build.sh       G3: the module with PSL1GHT, the PPU listing   -> IMAGE PS3 BUILD OK
#   sh player/tests/image/rpcs3_image.sh     G4: the module on the PPU in RPCS3             -> IMAGE RPCS3 OK
# Work files go to build/ (not committed).
.PHONY: check ps3 rpcs3 media clean
check:
	@sh ./run_mac.sh
ps3:
	@sh ./ps3_build.sh
rpcs3:
	@sh ./rpcs3_image.sh
media:
	@sh ../../tools/media/mkimages.sh
clean:
	@rm -rf build
