# Writes exports.def, stubs.S and names.c so the add-on offers the same functions as the Windows d3d11.dll.
import struct
import sys

data = open(sys.argv[1], "rb").read()
pe = struct.unpack_from("<I", data, 0x3C)[0]
count = struct.unpack_from("<H", data, pe + 6)[0]
optional = struct.unpack_from("<H", data, pe + 20)[0]
opt = pe + 24
sections = [struct.unpack_from("<8sIIII", data, opt + optional + i * 40) for i in range(count)]


def off(rva):
    for s in sections:
        if s[2] <= rva < s[2] + max(s[1], s[3]):
            return rva - s[2] + s[4]
    raise ValueError(hex(rva))


table = off(struct.unpack_from("<I", data, opt + 112)[0])
base, _, n_names, _, names_rva, ords_rva = struct.unpack_from("<6I", data, table + 16)
exports = []
for i in range(n_names):
    p = off(struct.unpack_from("<I", data, off(names_rva) + 4 * i)[0])
    name = data[p : data.index(b"\0", p)].decode("ascii")
    ordinal = base + struct.unpack_from("<H", data, off(ords_rva) + 2 * i)[0]
    exports.append((name, ordinal))

out = sys.argv[2]
with open(out + "/exports.def", "w") as f:
    f.write("LIBRARY d3d11\nEXPORTS\n")
    for i, (name, ordinal) in enumerate(exports):
        target = "Traced_D3D11CreateDevice" if name == "D3D11CreateDevice" else f"stub_{i}"
        f.write(f"  {name} = {target} @{ordinal}\n")
with open(out + "/stubs.S", "w") as f:
    f.write(".text\n")
    for i in range(len(exports)):
        f.write(f".globl stub_{i}\nstub_{i}:\n  jmp *(g_real+{8 * i})(%rip)\n")
    # Device context thunks: replace the stand-in (rcx) with the real object, then call its function.
    for i in range(160):
        f.write(f"thunk_{i}:\n  movq 8(%rcx), %rcx\n  movq (%rcx), %rax\n  jmp *{8 * i}(%rax)\n")
    f.write(".data\n.balign 8\n.globl g_thunks\ng_thunks:\n" + "".join(f"  .quad thunk_{i}\n" for i in range(160)))
with open(out + "/names.c", "w") as f:
    f.write("const char *g_exportNames[] = {" + ", ".join(f'"{n}"' for n, _ in exports) + "};\n")
    f.write(f"const int g_exportCount = {len(exports)};\nvoid *g_real[{len(exports)}];\n")
print(len(exports), "exports")
