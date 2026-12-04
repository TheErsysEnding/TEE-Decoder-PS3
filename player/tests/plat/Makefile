# player/tests/plat/Makefile - leaf 1.5's tests (platform and builds):
#   make -s -C player/tests/plat check    gate G1: the Mac platform's checks and their planted faults -> PLAT MAC OK
#   make -s -C player/tests/plat ps3      gate G2: sh ps3_build.sh (the PS3 build and its packages) -> PS3 PKG OK
#   make -s -C player/tests/plat rpcs3    gate G3: sh rpcs3_plat.sh (the PS3 platform in RPCS3) -> PLAT RPCS3 OK
#   make -s -C player/tests/plat tools    gate G4: sh tools_selftest.sh (the console tools, a stand-in console) -> PS3 TOOLS OK
#   make -s -C player/tests/plat hevc     the Mac build's HEVC block: sh hevc_mac.sh -> HEVC MAC OK
#   make -s -C player/tests/plat reclaim  V0.0.2 (node-2): a picture after the player's kept picture block:
#                                         sh reclaim_mac.sh -> RECLAIM MAC OK
#   make -s -C player/tests/plat maxsize  V0.0.2 (node-2): "Bild zu groß" names the largest size allowed:
#                                         sh maxsize_mac.sh -> MAXSIZE MAC OK
#   make -s -C player/tests/plat thumbstore  V0.0.2 (node-2): the viewer's placeholder without a decode of its own:
#                                         sh thumbstore_mac.sh -> THUMBSTORE MAC OK
# Work files go to build/ (ignored by git).
.PHONY: check ps3 rpcs3 tools hevc reclaim maxsize thumbstore clean
check:
	@sh ./check_mac.sh
ps3:
	@sh ./ps3_build.sh
rpcs3:
	@sh ./rpcs3_plat.sh
tools:
	@sh ./tools_selftest.sh
hevc:
	@sh ./hevc_mac.sh
reclaim:
	@sh ./reclaim_mac.sh
maxsize:
	@sh ./maxsize_mac.sh
thumbstore:
	@sh ./thumbstore_mac.sh
clean:
	@rm -rf build
