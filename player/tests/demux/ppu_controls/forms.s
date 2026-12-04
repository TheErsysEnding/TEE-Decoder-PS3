# forms.s - a planted control of build_check.sh for ppu_floats.mjs: hand-written PPU assembly (ELFv1, as ppu-gcc
# writes it). Every bad_* function holds a floating-point load or store whose address is not provably word-aligned
# (an odd or 2-mod-4 displacement on r1 or on an aligned base, an argument or a call's result as the base, r1 plus a
# variable index, indexed forms, update forms, a path or a loop pass that misaligns, a stack slot overwritten or
# reachable through memory, the callee's parameter save area, a floating-point or vector store or dcbz, a jump
# table's way in, TOC entries of an odd symbol, an odd offset and an outside symbol, a right shift, a mask of one
# bit, a register a call clobbers): the check must flag each. Every good_* function holds accesses it must prove
# aligned. Every form - lfs lfsu lfsx lfsux lfd lfdu lfdx lfdux stfs stfsu stfsx stfsux stfd stfdu stfdx stfdux
# stfiwx - is in a bad_ function.
# build_check.sh assembles this file (it must be real PPU assembly) and compares the flagged functions with the bad_
# ones.
	.file	"forms.s"
	.machine cell
	.section	".text"
	.align 2
	.globl bad_lfs_odd_stack
	.section	".opd","aw"
	.align 3
bad_lfs_odd_stack:
	.quad	.L.bad_lfs_odd_stack,.TOC.@tocbase,0
	.previous
	.type	bad_lfs_odd_stack, @function
.L.bad_lfs_odd_stack:
	lfs 1,-13(1)
	blr
	.size	bad_lfs_odd_stack,.-.L.bad_lfs_odd_stack
	.section	".text"
	.align 2
	.globl bad_lfd_disp2_stack
	.section	".opd","aw"
	.align 3
bad_lfd_disp2_stack:
	.quad	.L.bad_lfd_disp2_stack,.TOC.@tocbase,0
	.previous
	.type	bad_lfd_disp2_stack, @function
.L.bad_lfd_disp2_stack:
	lfd 1,-14(1)
	blr
	.size	bad_lfd_disp2_stack,.-.L.bad_lfd_disp2_stack
	.section	".text"
	.align 2
	.globl bad_stfs_odd_stack
	.section	".opd","aw"
	.align 3
bad_stfs_odd_stack:
	.quad	.L.bad_stfs_odd_stack,.TOC.@tocbase,0
	.previous
	.type	bad_stfs_odd_stack, @function
.L.bad_stfs_odd_stack:
	stfs 1,-15(1)
	blr
	.size	bad_stfs_odd_stack,.-.L.bad_stfs_odd_stack
	.section	".text"
	.align 2
	.globl bad_stfd_disp2_base
	.section	".opd","aw"
	.align 3
bad_stfd_disp2_base:
	.quad	.L.bad_stfd_disp2_base,.TOC.@tocbase,0
	.previous
	.type	bad_stfd_disp2_base, @function
.L.bad_stfd_disp2_base:
	addi 9,1,-32
	stfd 1,2(9)
	blr
	.size	bad_stfd_disp2_base,.-.L.bad_stfd_disp2_base
	.section	".text"
	.align 2
	.globl bad_lfs_arg
	.section	".opd","aw"
	.align 3
bad_lfs_arg:
	.quad	.L.bad_lfs_arg,.TOC.@tocbase,0
	.previous
	.type	bad_lfs_arg, @function
.L.bad_lfs_arg:
	lfs 1,0(3)
	blr
	.size	bad_lfs_arg,.-.L.bad_lfs_arg
	.section	".text"
	.align 2
	.globl bad_stfd_arg
	.section	".opd","aw"
	.align 3
bad_stfd_arg:
	.quad	.L.bad_stfd_arg,.TOC.@tocbase,0
	.previous
	.type	bad_stfd_arg, @function
.L.bad_stfd_arg:
	stfd 1,8(3)
	blr
	.size	bad_stfd_arg,.-.L.bad_stfd_arg
	.section	".text"
	.align 2
	.globl bad_lfd_r1_index
	.section	".opd","aw"
	.align 3
bad_lfd_r1_index:
	.quad	.L.bad_lfd_r1_index,.TOC.@tocbase,0
	.previous
	.type	bad_lfd_r1_index, @function
.L.bad_lfd_r1_index:
	add 9,1,3
	lfd 1,-16(9)
	blr
	.size	bad_lfd_r1_index,.-.L.bad_lfd_r1_index
	.section	".text"
	.align 2
	.globl bad_stfs_r1_index
	.section	".opd","aw"
	.align 3
bad_stfs_r1_index:
	.quad	.L.bad_stfs_r1_index,.TOC.@tocbase,0
	.previous
	.type	bad_stfs_r1_index, @function
.L.bad_stfs_r1_index:
	subf 9,3,1
	stfs 1,-16(9)
	blr
	.size	bad_stfs_r1_index,.-.L.bad_stfs_r1_index
	.section	".text"
	.align 2
	.globl bad_lfsx
	.section	".opd","aw"
	.align 3
bad_lfsx:
	.quad	.L.bad_lfsx,.TOC.@tocbase,0
	.previous
	.type	bad_lfsx, @function
.L.bad_lfsx:
	lfsx 1,3,4
	blr
	.size	bad_lfsx,.-.L.bad_lfsx
	.section	".text"
	.align 2
	.globl bad_lfsx_r1_index
	.section	".opd","aw"
	.align 3
bad_lfsx_r1_index:
	.quad	.L.bad_lfsx_r1_index,.TOC.@tocbase,0
	.previous
	.type	bad_lfsx_r1_index, @function
.L.bad_lfsx_r1_index:
	lfsx 1,1,3
	blr
	.size	bad_lfsx_r1_index,.-.L.bad_lfsx_r1_index
	.section	".text"
	.align 2
	.globl bad_lfdx_ra0
	.section	".opd","aw"
	.align 3
bad_lfdx_ra0:
	.quad	.L.bad_lfdx_ra0,.TOC.@tocbase,0
	.previous
	.type	bad_lfdx_ra0, @function
.L.bad_lfdx_ra0:
	lfdx 1,0,3
	blr
	.size	bad_lfdx_ra0,.-.L.bad_lfdx_ra0
	.section	".text"
	.align 2
	.globl bad_stfsx
	.section	".opd","aw"
	.align 3
bad_stfsx:
	.quad	.L.bad_stfsx,.TOC.@tocbase,0
	.previous
	.type	bad_stfsx, @function
.L.bad_stfsx:
	addi 9,1,-16
	stfsx 1,9,3
	blr
	.size	bad_stfsx,.-.L.bad_stfsx
	.section	".text"
	.align 2
	.globl bad_stfdx
	.section	".opd","aw"
	.align 3
bad_stfdx:
	.quad	.L.bad_stfdx,.TOC.@tocbase,0
	.previous
	.type	bad_stfdx, @function
.L.bad_stfdx:
	stfdx 1,3,4
	blr
	.size	bad_stfdx,.-.L.bad_stfdx
	.section	".text"
	.align 2
	.globl bad_stfiwx
	.section	".opd","aw"
	.align 3
bad_stfiwx:
	.quad	.L.bad_stfiwx,.TOC.@tocbase,0
	.previous
	.type	bad_stfiwx, @function
.L.bad_stfiwx:
	stfiwx 1,0,3
	blr
	.size	bad_stfiwx,.-.L.bad_stfiwx
	.section	".text"
	.align 2
	.globl bad_lfsu
	.section	".opd","aw"
	.align 3
bad_lfsu:
	.quad	.L.bad_lfsu,.TOC.@tocbase,0
	.previous
	.type	bad_lfsu, @function
.L.bad_lfsu:
	addi 9,1,-32
	lfsu 1,2(9)
	blr
	.size	bad_lfsu,.-.L.bad_lfsu
	.section	".text"
	.align 2
	.globl bad_lfdu
	.section	".opd","aw"
	.align 3
bad_lfdu:
	.quad	.L.bad_lfdu,.TOC.@tocbase,0
	.previous
	.type	bad_lfdu, @function
.L.bad_lfdu:
	lfdu 1,8(3)
	blr
	.size	bad_lfdu,.-.L.bad_lfdu
	.section	".text"
	.align 2
	.globl bad_stfsu
	.section	".opd","aw"
	.align 3
bad_stfsu:
	.quad	.L.bad_stfsu,.TOC.@tocbase,0
	.previous
	.type	bad_stfsu, @function
.L.bad_stfsu:
	mr 9,1
	stfsu 1,-31(9)
	blr
	.size	bad_stfsu,.-.L.bad_stfsu
	.section	".text"
	.align 2
	.globl bad_stfdu
	.section	".opd","aw"
	.align 3
bad_stfdu:
	.quad	.L.bad_stfdu,.TOC.@tocbase,0
	.previous
	.type	bad_stfdu, @function
.L.bad_stfdu:
	stfdu 1,-8(3)
	blr
	.size	bad_stfdu,.-.L.bad_stfdu
	.section	".text"
	.align 2
	.globl bad_lfsux
	.section	".opd","aw"
	.align 3
bad_lfsux:
	.quad	.L.bad_lfsux,.TOC.@tocbase,0
	.previous
	.type	bad_lfsux, @function
.L.bad_lfsux:
	addi 9,1,-32
	lfsux 1,9,3
	blr
	.size	bad_lfsux,.-.L.bad_lfsux
	.section	".text"
	.align 2
	.globl bad_lfdux
	.section	".opd","aw"
	.align 3
bad_lfdux:
	.quad	.L.bad_lfdux,.TOC.@tocbase,0
	.previous
	.type	bad_lfdux, @function
.L.bad_lfdux:
	lfdux 1,3,4
	blr
	.size	bad_lfdux,.-.L.bad_lfdux
	.section	".text"
	.align 2
	.globl bad_stfsux
	.section	".opd","aw"
	.align 3
bad_stfsux:
	.quad	.L.bad_stfsux,.TOC.@tocbase,0
	.previous
	.type	bad_stfsux, @function
.L.bad_stfsux:
	stfsux 1,3,4
	blr
	.size	bad_stfsux,.-.L.bad_stfsux
	.section	".text"
	.align 2
	.globl bad_stfdux
	.section	".opd","aw"
	.align 3
bad_stfdux:
	.quad	.L.bad_stfdux,.TOC.@tocbase,0
	.previous
	.type	bad_stfdux, @function
.L.bad_stfdux:
	addi 9,1,-32
	stfdux 1,9,3
	blr
	.size	bad_stfdux,.-.L.bad_stfdux
	.section	".text"
	.align 2
	.globl bad_after_update
	.section	".opd","aw"
	.align 3
bad_after_update:
	.quad	.L.bad_after_update,.TOC.@tocbase,0
	.previous
	.type	bad_after_update, @function
.L.bad_after_update:
	addi 9,1,-32
	lbzu 10,1(9)
	lfs 1,4(9)
	blr
	.size	bad_after_update,.-.L.bad_after_update
	.section	".text"
	.align 2
	.globl bad_join
	.section	".opd","aw"
	.align 3
bad_join:
	.quad	.L.bad_join,.TOC.@tocbase,0
	.previous
	.type	bad_join, @function
.L.bad_join:
	cmpdi 7,3,0
	addi 9,1,-32
	beq 7,.Lbad_join
	addi 9,1,-31
.Lbad_join:
	lfs 1,0(9)
	blr
	.size	bad_join,.-.L.bad_join
	.section	".text"
	.align 2
	.globl bad_loop
	.section	".opd","aw"
	.align 3
bad_loop:
	.quad	.L.bad_loop,.TOC.@tocbase,0
	.previous
	.type	bad_loop, @function
.L.bad_loop:
	addi 9,1,-64
	li 10,4
	mtctr 10
.Lbad_loop:
	lfs 1,0(9)
	addi 9,9,2
	bdnz .Lbad_loop
	blr
	.size	bad_loop,.-.L.bad_loop
	.section	".text"
	.align 2
	.globl bad_call_result
	.section	".opd","aw"
	.align 3
bad_call_result:
	.quad	.L.bad_call_result,.TOC.@tocbase,0
	.previous
	.type	bad_call_result, @function
.L.bad_call_result:
	mflr 0
	std 0,16(1)
	stdu 1,-128(1)
	addi 3,1,112
	bl fill
	nop
	lfs 1,0(3)
	addi 1,1,128
	ld 0,16(1)
	mtlr 0
	blr
	.size	bad_call_result,.-.L.bad_call_result
	.section	".text"
	.align 2
	.globl bad_param_area
	.section	".opd","aw"
	.align 3
bad_param_area:
	.quad	.L.bad_param_area,.TOC.@tocbase,0
	.previous
	.type	bad_param_area, @function
.L.bad_param_area:
	mflr 0
	std 0,16(1)
	stdu 1,-128(1)
	rldicr 9,3,0,61
	std 9,48(1)
	bl fill
	nop
	ld 9,48(1)
	lfs 1,0(9)
	addi 1,1,128
	ld 0,16(1)
	mtlr 0
	blr
	.size	bad_param_area,.-.L.bad_param_area
	.section	".text"
	.align 2
	.globl bad_slot_overwritten
	.section	".opd","aw"
	.align 3
bad_slot_overwritten:
	.quad	.L.bad_slot_overwritten,.TOC.@tocbase,0
	.previous
	.type	bad_slot_overwritten, @function
.L.bad_slot_overwritten:
	addi 9,1,-32
	std 9,-16(1)
	stw 3,-12(1)
	ld 9,-16(1)
	lfs 1,0(9)
	blr
	.size	bad_slot_overwritten,.-.L.bad_slot_overwritten
	.section	".text"
	.align 2
	.globl bad_slot_escaped
	.section	".opd","aw"
	.align 3
bad_slot_escaped:
	.quad	.L.bad_slot_escaped,.TOC.@tocbase,0
	.previous
	.type	bad_slot_escaped, @function
.L.bad_slot_escaped:
	addi 9,1,-32
	std 9,-16(1)
	addi 10,1,-16
	std 10,0(3)
	ld 11,0(4)
	std 3,0(11)
	ld 9,-16(1)
	lfs 1,0(9)
	blr
	.size	bad_slot_escaped,.-.L.bad_slot_escaped
	.section	".text"
	.align 2
	.globl bad_jump_table
	.section	".opd","aw"
	.align 3
bad_jump_table:
	.quad	.L.bad_jump_table,.TOC.@tocbase,0
	.previous
	.type	bad_jump_table, @function
.L.bad_jump_table:
	addi 9,1,-31
	mtctr 3
	cmpdi 7,4,0
	beq 7,.Lbad_jt_go
	addi 9,1,-32
	b .Lbad_jt_case
.Lbad_jt_go:
	bctr
.Lbad_jt_case:
	lfs 1,0(9)
	blr
.Lbad_jt_table:
	.long .Lbad_jt_case-.Lbad_jt_table
	.size	bad_jump_table,.-.L.bad_jump_table
	.section	".text"
	.align 2
	.globl bad_toc_odd_symbol
	.section	".opd","aw"
	.align 3
bad_toc_odd_symbol:
	.quad	.L.bad_toc_odd_symbol,.TOC.@tocbase,0
	.previous
	.type	bad_toc_odd_symbol, @function
.L.bad_toc_odd_symbol:
	ld 9,.LCodd@toc(2)
	lfs 1,0(9)
	blr
	.size	bad_toc_odd_symbol,.-.L.bad_toc_odd_symbol
	.section	".text"
	.align 2
	.globl bad_toc_offset
	.section	".opd","aw"
	.align 3
bad_toc_offset:
	.quad	.L.bad_toc_offset,.TOC.@tocbase,0
	.previous
	.type	bad_toc_offset, @function
.L.bad_toc_offset:
	ld 9,.LCplus1@toc(2)
	lfs 1,0(9)
	blr
	.size	bad_toc_offset,.-.L.bad_toc_offset
	.section	".text"
	.align 2
	.globl bad_toc_extern
	.section	".opd","aw"
	.align 3
bad_toc_extern:
	.quad	.L.bad_toc_extern,.TOC.@tocbase,0
	.previous
	.type	bad_toc_extern, @function
.L.bad_toc_extern:
	ld 9,.LCext@toc(2)
	lfd 1,0(9)
	blr
	.size	bad_toc_extern,.-.L.bad_toc_extern
	.section	".text"
	.align 2
	.globl bad_shift_right
	.section	".opd","aw"
	.align 3
bad_shift_right:
	.quad	.L.bad_shift_right,.TOC.@tocbase,0
	.previous
	.type	bad_shift_right, @function
.L.bad_shift_right:
	rldicr 9,3,0,61
	srdi 9,9,1
	lfs 1,0(9)
	blr
	.size	bad_shift_right,.-.L.bad_shift_right
	.section	".text"
	.align 2
	.globl bad_mask_one_bit
	.section	".opd","aw"
	.align 3
bad_mask_one_bit:
	.quad	.L.bad_mask_one_bit,.TOC.@tocbase,0
	.previous
	.type	bad_mask_one_bit, @function
.L.bad_mask_one_bit:
	rldicr 9,3,0,62
	lfs 1,0(9)
	blr
	.size	bad_mask_one_bit,.-.L.bad_mask_one_bit
	.section	".text"
	.align 2
	.globl bad_call_clobbers
	.section	".opd","aw"
	.align 3
bad_call_clobbers:
	.quad	.L.bad_call_clobbers,.TOC.@tocbase,0
	.previous
	.type	bad_call_clobbers, @function
.L.bad_call_clobbers:
	mflr 0
	std 0,16(1)
	stdu 1,-128(1)
	rldicr 11,3,0,61
	bl fill
	nop
	lfs 1,0(11)
	addi 1,1,128
	ld 0,16(1)
	mtlr 0
	blr
	.size	bad_call_clobbers,.-.L.bad_call_clobbers
	.section	".text"
	.align 2
	.globl bad_cond_call
	.section	".opd","aw"
	.align 3
bad_cond_call:
	.quad	.L.bad_cond_call,.TOC.@tocbase,0
	.previous
	.type	bad_cond_call, @function
.L.bad_cond_call:
	rldicr 12,3,0,61
	cmpdi 7,4,0
	beql- 7,fill
	lfs 1,0(12)
	blr
	.size	bad_cond_call,.-.L.bad_cond_call
	.section	".text"
	.align 2
	.globl bad_vector_store_slot
	.section	".opd","aw"
	.align 3
bad_vector_store_slot:
	.quad	.L.bad_vector_store_slot,.TOC.@tocbase,0
	.previous
	.type	bad_vector_store_slot, @function
.L.bad_vector_store_slot:
	addi 9,1,-32
	std 9,-16(1)
	li 10,-16
	stvx 0,1,10
	ld 9,-16(1)
	lfs 1,0(9)
	blr
	.size	bad_vector_store_slot,.-.L.bad_vector_store_slot
	.section	".text"
	.align 2
	.globl bad_fp_store_slot
	.section	".opd","aw"
	.align 3
bad_fp_store_slot:
	.quad	.L.bad_fp_store_slot,.TOC.@tocbase,0
	.previous
	.type	bad_fp_store_slot, @function
.L.bad_fp_store_slot:
	rldicr 9,3,0,61
	std 9,-16(1)
	li 10,-16
	stfdx 1,10,1
	ld 9,-16(1)
	lfs 1,0(9)
	blr
	.size	bad_fp_store_slot,.-.L.bad_fp_store_slot
	.section	".text"
	.align 2
	.globl bad_dcbz_slot
	.section	".opd","aw"
	.align 3
bad_dcbz_slot:
	.quad	.L.bad_dcbz_slot,.TOC.@tocbase,0
	.previous
	.type	bad_dcbz_slot, @function
.L.bad_dcbz_slot:
	addi 9,1,-64
	std 9,-128(1)
	addi 10,1,-128
	dcbz 0,10
	ld 9,-128(1)
	lfs 1,4(9)
	blr
	.size	bad_dcbz_slot,.-.L.bad_dcbz_slot
	.section	".text"
	.align 2
	.globl good_stack
	.section	".opd","aw"
	.align 3
good_stack:
	.quad	.L.good_stack,.TOC.@tocbase,0
	.previous
	.type	good_stack, @function
.L.good_stack:
	stfd 1,-16(1)
	lfs 1,-12(1)
	stfs 1,-8(1)
	lfd 1,-16(1)
	blr
	.size	good_stack,.-.L.good_stack
	.section	".text"
	.align 2
	.globl good_r1_const_index
	.section	".opd","aw"
	.align 3
good_r1_const_index:
	.quad	.L.good_r1_const_index,.TOC.@tocbase,0
	.previous
	.type	good_r1_const_index, @function
.L.good_r1_const_index:
	li 4,16
	lfsx 1,1,4
	addi 9,1,-32
	stfdx 1,9,4
	blr
	.size	good_r1_const_index,.-.L.good_r1_const_index
	.section	".text"
	.align 2
	.globl good_mask
	.section	".opd","aw"
	.align 3
good_mask:
	.quad	.L.good_mask,.TOC.@tocbase,0
	.previous
	.type	good_mask, @function
.L.good_mask:
	rldicr 9,3,0,61
	lfs 1,4(9)
	stfs 1,8(9)
	stfiwx 1,0,9
	blr
	.size	good_mask,.-.L.good_mask
	.section	".text"
	.align 2
	.globl good_clrrdi_index
	.section	".opd","aw"
	.align 3
good_clrrdi_index:
	.quad	.L.good_clrrdi_index,.TOC.@tocbase,0
	.previous
	.type	good_clrrdi_index, @function
.L.good_clrrdi_index:
	clrrdi 9,3,2
	sldi 10,4,2
	lfsx 1,9,10
	stfsx 1,9,10
	lfdux 2,9,10
	blr
	.size	good_clrrdi_index,.-.L.good_clrrdi_index
	.section	".text"
	.align 2
	.globl good_rlwinm
	.section	".opd","aw"
	.align 3
good_rlwinm:
	.quad	.L.good_rlwinm,.TOC.@tocbase,0
	.previous
	.type	good_rlwinm, @function
.L.good_rlwinm:
	rlwinm 9,3,0,0,29
	lfs 1,0(9)
	blr
	.size	good_rlwinm,.-.L.good_rlwinm
	.section	".text"
	.align 2
	.globl good_toc
	.section	".opd","aw"
	.align 3
good_toc:
	.quad	.L.good_toc,.TOC.@tocbase,0
	.previous
	.type	good_toc, @function
.L.good_toc:
	ld 9,.LCc4@toc(2)
	lfs 1,0(9)
	ld 9,.LCwords@toc(2)
	lfs 2,4(9)
	blr
	.size	good_toc,.-.L.good_toc
	.section	".text"
	.align 2
	.globl good_update
	.section	".opd","aw"
	.align 3
good_update:
	.quad	.L.good_update,.TOC.@tocbase,0
	.previous
	.type	good_update, @function
.L.good_update:
	addi 9,1,-32
	lfsu 1,4(9)
	stfdu 1,8(9)
	lfs 1,4(9)
	blr
	.size	good_update,.-.L.good_update
	.section	".text"
	.align 2
	.globl good_loop
	.section	".opd","aw"
	.align 3
good_loop:
	.quad	.L.good_loop,.TOC.@tocbase,0
	.previous
	.type	good_loop, @function
.L.good_loop:
	rldicr 9,3,0,61
	li 10,4
	mtctr 10
.Lgood_loop:
	lfs 1,0(9)
	addi 9,9,4
	bdnz .Lgood_loop
	blr
	.size	good_loop,.-.L.good_loop
	.section	".text"
	.align 2
	.globl good_slot
	.section	".opd","aw"
	.align 3
good_slot:
	.quad	.L.good_slot,.TOC.@tocbase,0
	.previous
	.type	good_slot, @function
.L.good_slot:
	rldicr 9,3,0,61
	std 9,-16(1)
	li 9,1
	ld 9,-16(1)
	lfs 1,0(9)
	blr
	.size	good_slot,.-.L.good_slot
	.section	".text"
	.align 2
	.globl good_callee_saved
	.section	".opd","aw"
	.align 3
good_callee_saved:
	.quad	.L.good_callee_saved,.TOC.@tocbase,0
	.previous
	.type	good_callee_saved, @function
.L.good_callee_saved:
	mflr 0
	std 31,-8(1)
	std 0,16(1)
	stdu 1,-128(1)
	rldicr 31,3,0,61
	bl fill
	nop
	lfs 1,0(31)
	addi 1,1,128
	ld 0,16(1)
	ld 31,-8(1)
	mtlr 0
	blr
	.size	good_callee_saved,.-.L.good_callee_saved
	.section	".text"
	.align 2
	.globl good_join
	.section	".opd","aw"
	.align 3
good_join:
	.quad	.L.good_join,.TOC.@tocbase,0
	.previous
	.type	good_join, @function
.L.good_join:
	cmpdi 7,3,0
	addi 9,1,-32
	beq 7,.Lgood_join
	addi 9,1,-48
.Lgood_join:
	lfs 1,0(9)
	blr
	.size	good_join,.-.L.good_join
	.section	".toc","aw"
.LCodd:
	.quad	odd_word
.LCplus1:
	.quad	words+1
.LCext:
	.quad	elsewhere
.LCwords:
	.quad	words
.LCc4:
	.quad	.Lc4
	.section	".data"
	.align 2
words:
	.long	0
	.long	0
	.byte	1
odd_word:
	.byte	0,0,0,0
	.section	.rodata.cst4,"aM",@progbits,4
	.align 2
.Lc4:
	.long	1065353216
