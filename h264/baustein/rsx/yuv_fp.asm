!!ARBfp1.0
OPTION NV_fragment_program2;
# TEE Decoder: Y, Cb, Cr (three 8-bit textures at one coordinate) to RGB, BT.709 limited range.
# cgcomp -a reads the form cgc's fp40 profile prints, but drops constants; the two constant vectors
# come in as texture coordinates 1 and 2 instead (the same at every corner of the quad):
#   texcoord[1] = { 255/219, -16/255, -128/255, 1 }
#   texcoord[2] = { Cr->R 1.7927, Cb->G -0.2132, Cr->G -0.5329, Cb->B 2.1124 }
# One input attribute per instruction (an NV40 rule).
TEMP R0;
TEMP R1;
TEMP R2;
TEMP R3;
TEX   R0.x, fragment.texcoord[0], texture[0], 2D;
TEX   R1.x, fragment.texcoord[0], texture[1], 2D;
TEX   R2.x, fragment.texcoord[0], texture[2], 2D;
ADDR  R0.x, R0.x, fragment.texcoord[1].y;
MULR  R0.x, R0.x, fragment.texcoord[1].x;
ADDR  R1.x, R1.x, fragment.texcoord[1].z;
ADDR  R2.x, R2.x, fragment.texcoord[1].z;
MADR  R3.x, R2.x, fragment.texcoord[2].x, R0.x;
MADR  R3.y, R1.x, fragment.texcoord[2].y, R0.x;
MADR  R3.y, R2.x, fragment.texcoord[2].z, R3.y;
MADR  R3.z, R1.x, fragment.texcoord[2].w, R0.x;
MOVR  R3.w, fragment.texcoord[1].w;
MOVR  result.color, R3;
END
