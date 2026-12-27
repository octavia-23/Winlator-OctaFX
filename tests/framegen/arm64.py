"""Optional ARM64 instruction test. Requires NDK 29, unicorn and pyelftools."""
import os
from pathlib import Path
import subprocess
import tempfile
import random
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_SP, UC_ARM64_REG_LR

root = Path(__file__).resolve().parents[2]
sdk = Path(os.environ.get("ANDROID_HOME", Path.home()/"AppData/Local/Android/Sdk"))
clang = next(sdk.glob("ndk/29.*/toolchains/llvm/prebuilt/*/bin/clang++.exe" if os.name=="nt"
                      else "ndk/29.*/toolchains/llvm/prebuilt/*/bin/clang++"))
source = (root/"app/src/main/cpp/winlator/renderer/effectcomposer/npu_frame_interpolator.cpp").read_text()
code = """
#include <arm_neon.h>
#include <algorithm>
#include <cstdlib>
#include <cstdint>
constexpr int W=223,H=222,S=232;
int8_t m_flowX[49],m_flowY[49],m_filteredFlowX[49],m_filteredFlowY[49];
uint8_t la[56*56],lb[56*56];
""" + source[source.index("void NPUFrameInterpolator::extractLumaSlice"):
             source.index("bool NPUFrameInterpolator::interpolate(")].replace("NPUFrameInterpolator::","") + """
extern "C" void test() {
    auto a=(uint8_t*)0x400000, b=(uint8_t*)0x500000, c=(uint8_t*)0x600000;
    extractLumaSlice(a,S,la,56,0,56);
    extractLumaSlice(b,S,lb,56,0,56);
    computeBlockMotionSlice(la,lb,m_flowX,m_flowY,56,56,0,7);
    filterMotionField(7,7);
    synthesizeFrameSlice(a,S,b,S,c,S,m_filteredFlowX,m_filteredFlowY,W,H,56,56,0,H);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp)/"test.cpp"
    src.write_text(code)
    binary = src.with_suffix(".elf")
    subprocess.run([str(clang), "--target=aarch64-linux-android28", "-std=c++17", "-O2",
        "-fno-stack-protector", "-fno-exceptions", "-nostdlib", "-static", "-Wl,-e,test",
        str(src), "-o", str(binary)], check=True)
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(0x10000,0x800000)
    with binary.open("rb") as stream:
        elf=ELFFile(stream)
        entry=elf.header.e_entry
        for seg in elf.iter_segments():
            if seg.header.p_type=="PT_LOAD" and seg.header.p_filesz:
                cpu.mem_write(seg.header.p_vaddr,seg.data())
    W,H,S=223,222,232
    rng=random.Random(824)
    a=rng.randbytes(S*H*4)
    cpu.mem_write(0x400000,a)
    for dx,dy in [(0,0),(8,0),(-8,0),(0,16),(0,-16),(8,-8),(-16,8)]:
        b=bytearray(len(a))
        for y in range(H):
            for x in range(W):
                i,j=4*(y*S+x),4*(((y-dy)%H)*S+(x-dx)%W)
                b[i:i+4]=a[j:j+4]
        cpu.mem_write(0x500000,bytes(b))
        cpu.mem_write(0x600000,b'Z'*len(a))
        cpu.reg_write(UC_ARM64_REG_SP,0x7ff000)
        cpu.reg_write(UC_ARM64_REG_LR,0x700000)
        cpu.emu_start(entry,0x700000,timeout=10000000)
        from unicorn.arm64_const import UC_ARM64_REG_PC
        assert cpu.reg_read(UC_ARM64_REG_PC)==0x700000
        c=cpu.mem_read(0x600000,len(a))
        for y in range(H):
            assert c[(y*S+W)*4:(y+1)*S*4]==b'Z'*((S-W)*4)
            assert all(v==255 for v in c[y*S*4+3:(y*S+W)*4:4])
        errors=[abs(c[i]-a[i-2*(dy*S+dx)]) for y in range(64,158) for x in range(64,159)
                for i in range((y*S+x)*4,(y*S+x)*4+3)]
        mae=sum(errors)/len(errors)
        print("ARM64",dx,dy,"MAE",round(mae,4))
        assert mae < 0.2
print("PASS ARM64 motion, partial blocks, padded rows and alpha")
