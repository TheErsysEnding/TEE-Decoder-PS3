!!ARBvp1.0
# TEE Decoder: a screen quad - the position (clip space) and three texture coordinates passed through.
# Written with the plain names: cgcomp -a ignores ATTRIB / OUTPUT aliases.
MOV result.position, vertex.position;
MOV result.texcoord[0], vertex.texcoord[0];
MOV result.texcoord[1], vertex.texcoord[1];
MOV result.texcoord[2], vertex.texcoord[2];
END
