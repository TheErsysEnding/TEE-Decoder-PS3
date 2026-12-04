# player/tests/render/Makefile - the renderer's Mac tests (leaf 1.2; the player's builds are player/mac, player/ps3).
#
#   make -C player/tests/render check    G1: text_unit (the text layer's layout against the font data), mac_test
#                                        (every pixel of the test scenes against an independent oracle, text against
#                                        FreeType, planted faults, the draw list's cost), the "no allocation" scan of
#                                        the portable renderer, and - when player/assets/gen has the fonts - the text
#                                        layer linked with them; prints "RENDER MAC OK" last when everything holds
#   make -C player/tests/render fonts    out/gen/test_fonts.c only (ps3_build.sh needs it)
#
# Output in out/ (not in git): out/mac/*.png (the scenes at 1920x1080 and 1280x720), out/gen/test_fonts.c (the tests'
# own SDF fonts, made by mkfont.c with FreeType from Lato / Source Code Pro).
.SUFFIXES:
.DELETE_ON_ERROR:

CC      := clang
P       := ../..
CORE    := $(P)/src/core
REND    := $(P)/src/render
FT_INC  := /opt/homebrew/include/freetype2
FT_LIB  := /opt/homebrew/lib
# the TTF files: assets/fonts (leaf 1.1's copies) when there, else Homebrew's rdoc template (the same files)
HB_FONTS := $(dir $(lastword $(sort $(wildcard /opt/homebrew/Library/Homebrew/vendor/portable-ruby/*/lib/ruby/gems/*/gems/rdoc-*/lib/rdoc/generator/template/darkfish/fonts/Lato-Regular.ttf))))
FONTS   := $(if $(wildcard $(P)/assets/fonts/Lato-Regular.ttf),$(P)/assets/fonts/,$(HB_FONTS))
LATO    := $(FONTS)Lato-Regular.ttf
MONO    := $(FONTS)SourceCodePro-Regular.ttf

CFLAGS  := -std=gnu99 -O2 -Wall -Wextra -Werror -ffp-contract=off -I$(CORE) -I$(REND) -I.
RENDER  := $(REND)/render.c $(REND)/text.c $(P)/src/plat/mac/render_soft.c
HDRS    := $(CORE)/mp_render.h $(CORE)/mp_font.h $(CORE)/mp_plat.h $(REND)/rshade.h $(REND)/rinternal.h scenes.h

# the player's generated fonts (leaf 1.1), when there: the text layer must link with them
GEN_FONTS := $(wildcard $(P)/assets/gen/mp_fonts.c)
GEN_SRCS  := $(if $(GEN_FONTS),$(GEN_FONTS) $(wildcard $(P)/assets/gen/mp_font_*.c))

.PHONY: check fonts clean print-lato
check: out/text_unit out/mac_test out/mac_test_san
	@./out/text_unit
	@sh ./alloc_scan.sh $(REND)/render.c $(REND)/text.c
	@./out/mac_test_san --garbage
	@$(if $(GEN_FONTS),$(MAKE) --no-print-directory out/assets_link && ./out/assets_link,echo "assets/gen has no fonts yet: the link with them is not checked")
	@./out/mac_test "$(LATO)"

fonts: out/gen/test_fonts.c

print-lato:
	@echo "$(LATO)"

out/mkfont: mkfont.c
	@mkdir -p out
	@$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -I$(FT_INC) $< -L$(FT_LIB) -lfreetype -lm -o $@

out/gen/test_fonts.c: out/mkfont $(LATO) $(MONO)
	@mkdir -p out/gen
	@./out/mkfont $@ "$(LATO)" "$(MONO)"

out/test_fonts.o: out/gen/test_fonts.c $(CORE)/mp_font.h
	@$(CC) $(CFLAGS) -c $< -o $@

out/mac_test: mac_test.c scenes.c plat_stub.c $(RENDER) out/test_fonts.o $(HDRS)
	@mkdir -p out/mac
	@$(CC) $(CFLAGS) -I$(FT_INC) mac_test.c scenes.c plat_stub.c $(RENDER) out/test_fonts.o -L$(FT_LIB) -lfreetype -lz -lm -o $@

# the same, under AddressSanitizer and UndefinedBehaviorSanitizer (every report is fatal): the garbage-in test
out/mac_test_san: mac_test.c scenes.c plat_stub.c $(RENDER) out/gen/test_fonts.c $(HDRS)
	@mkdir -p out/mac
	@$(CC) $(CFLAGS) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -I$(FT_INC) \
	 mac_test.c scenes.c plat_stub.c $(RENDER) out/gen/test_fonts.c -L$(FT_LIB) -lfreetype -lz -lm -o $@

out/text_unit: text_unit.c $(REND)/text.c out/test_fonts.o $(HDRS)
	@$(CC) $(CFLAGS) text_unit.c $(REND)/text.c out/test_fonts.o -lm -o $@

out/assets_link: assets_link.c plat_stub.c $(RENDER) $(GEN_SRCS) $(HDRS)
	@mkdir -p out/mac
	@$(CC) $(CFLAGS) -I$(P)/assets/gen assets_link.c plat_stub.c $(RENDER) $(GEN_SRCS) -lz -lm -o $@

out/rsxsim: rsxsim.c $(REND)/rshade.h
	@mkdir -p out
	@$(CC) $(CFLAGS) $< -lm -o $@

out/compare: compare.c
	@mkdir -p out
	@$(CC) $(CFLAGS) $< -lz -o $@

clean:
	rm -rf out
