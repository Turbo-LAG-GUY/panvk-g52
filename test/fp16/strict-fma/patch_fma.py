# Rewrite every GLSL.std.450 Fma (ext inst 50) in a SPIR-V module as OpFmaKHR (opcode 4427, SPV_KHR_fma), which
# NIR reads as a strict (must-fuse) ffma, and add OpCapability FMAKHR (6030) + OpExtension "SPV_KHR_fma".
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
w = list(struct.unpack(f"<{len(open(src,'rb').read())//4}I", open(src, "rb").read()))
head, body, i = w[:5], [], 5
while i < len(w):
    wc, op = w[i] >> 16, w[i] & 0xffff
    body.append(w[i:i + wc]); i += wc
def string_words(s):
    b = s.encode() + b"\0"; b += b"\0" * (-len(b) % 4)
    return list(struct.unpack(f"<{len(b)//4}I", b))
glsl = [ins[1] for ins in body if ins[0] & 0xffff == 11 and bytes(struct.pack(f"<{len(ins)-2}I", *ins[2:])).rstrip(b"\0") == b"GLSL.std.450"]
out, n, added = [], 0, False
for k, ins in enumerate(body):
    op = ins[0] & 0xffff
    if op == 12 and ins[3] in glsl and ins[4] == 50:          # OpExtInst rtype rid set Fma a b c
        ins = [(6 << 16) | 4427, ins[1], ins[2], ins[5], ins[6], ins[7]]; n += 1
    out.append(ins)
    if op == 17 and not added and (k + 1 == len(body) or body[k + 1][0] & 0xffff != 17):
        out.append([(2 << 16) | 17, 6030])
        ext = string_words("SPV_KHR_fma"); out.append([((1 + len(ext)) << 16) | 10] + ext); added = True
words = head + [x for ins in out for x in ins]
open(dst, "wb").write(struct.pack(f"<{len(words)}I", *words))
print(f"{n} Fma -> OpFmaKHR, capability added: {added}, {len(w)} -> {len(words)} words")
