#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/cgbi.hpp"
#include "core/cci_parser.hpp"
#include "miniz.h"

namespace fs = std::filesystem;

namespace {

void push_u8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }
void push_u16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v & 0xFF));
    b.push_back(uint8_t((v >> 8) & 0xFF));
}
void push_i16(std::vector<uint8_t>& b, int16_t v) { push_u16(b, uint16_t(v)); }
void push_u32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t((v >> (8 * i)) & 0xFF));
}
void push_i32(std::vector<uint8_t>& b, int32_t v) { push_u32(b, uint32_t(v)); }
void push_str(std::vector<uint8_t>& b, const std::string& s, bool zero = true) {
    b.insert(b.end(), s.begin(), s.end());
    if (zero) b.push_back(0);
}
void push_chunk(std::vector<uint8_t>& b, uint16_t id, const std::vector<uint8_t>& payload) {
    push_u16(b, id);
    push_u16(b, 0);
    push_u32(b, uint32_t(payload.size()));
    b.insert(b.end(), payload.begin(), payload.end());
}

void push_be32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(uint8_t((v >> 24) & 0xFF));
    b.push_back(uint8_t((v >> 16) & 0xFF));
    b.push_back(uint8_t((v >> 8) & 0xFF));
    b.push_back(uint8_t(v & 0xFF));
}
void push_png_chunk(std::vector<uint8_t>& b, const char* type4, const std::vector<uint8_t>& payload) {
    push_be32(b, uint32_t(payload.size()));
    size_t crc_start = b.size();
    b.insert(b.end(), type4, type4 + 4);
    b.insert(b.end(), payload.begin(), payload.end());
    mz_ulong crc = mz_crc32(MZ_CRC32_INIT, b.data() + crc_start, b.size() - crc_start);
    push_be32(b, uint32_t(crc));
}

std::vector<uint8_t> make_synthetic_cci() {
    std::vector<uint8_t> cci;
    // Header (16 bytes): PAME + runtime=1 + reserved + build=258
    push_str(cci, "PAME", false);
    push_u16(cci, 1);
    push_u16(cci, 0);
    push_u32(cci, 0);
    push_u32(cci, 258);

    // CH_APPHEADER (0x2223)
    {
        std::vector<uint8_t> p(108, 0);
        // width=320 @12, height=480 @14
        p[12] = 0x40; p[13] = 0x01;
        p[14] = 0xE0; p[15] = 0x01;
        // frame_count=1 @100, frame_rate=60 @104
        p[100] = 1;
        p[104] = 60;
        push_chunk(cci, 0x2223, p);
    }

    // CH_FRAMEITEMS (0x2229): 1 Active object "hero" handle=0 using image_id=1
    {
        std::vector<uint8_t> items;
        push_u32(items, 1);  // object count

        std::vector<uint8_t> hdr;
        push_i16(hdr, 0);     // handle
        push_i16(hdr, 2);     // OBJ_ACTIVE
        push_u16(hdr, 0);     // flags
        push_u16(hdr, 0);
        push_u32(hdr, 0);     // ink_effect
        push_u32(hdr, 0);     // ink_param
        push_chunk(items, 0x4444, hdr);

        std::vector<uint8_t> nm;
        push_str(nm, "hero", true);
        push_chunk(items, 0x4445, nm);

        std::vector<uint8_t> props(0x32, 0);
        // o_anim = 0x32 @6, oe_flags=0 @16, flags2=8 (visible_at_start) @42
        props[6] = 0x32;
        props[42] = 0x08;
        std::vector<uint8_t> anim;
        push_u16(anim, 0);
        push_u16(anim, 1);   // 1 anim
        push_u16(anim, 6);   // anim[0] offset inside anim block
        for (int d = 0; d < 32; ++d) push_u16(anim, d == 0 ? 64 : 0);
        push_u8(anim, 20);   // min_speed
        push_u8(anim, 40);   // max_speed
        push_u16(anim, 0);   // repeat
        push_u16(anim, 0);   // back_to
        push_u16(anim, 1);   // 1 frame
        push_u16(anim, 1);   // image_id = 1
        props.insert(props.end(), anim.begin(), anim.end());
        push_chunk(items, 0x4446, props);
        push_chunk(items, 0x7F7F, {});
        push_chunk(cci, 0x2229, items);
    }

    // CH_FRAME (0x3333)
    {
        std::vector<uint8_t> fr;
        std::vector<uint8_t> fhdr;
        push_i32(fhdr, 320);
        push_i32(fhdr, 480);
        push_u32(fhdr, 0x00332211);
        push_u32(fhdr, 0);
        push_chunk(fr, 0x3334, fhdr);

        std::vector<uint8_t> fname;
        push_str(fname, "test_stage", true);
        push_chunk(fr, 0x3335, fname);

        std::vector<uint8_t> layers;
        push_u32(layers, 1);
        push_u32(layers, 0);
        push_u32(layers, 65536);  // x_coef = 1.0 (16.16)
        push_u32(layers, 65536);  // y_coef = 1.0 (16.16)
        push_u32(layers, 0);
        push_u32(layers, 0);
        push_str(layers, "Main", true);
        push_chunk(fr, 0x3341, layers);

        std::vector<uint8_t> inst;
        push_u32(inst, 1);
        push_u16(inst, 0);   // instance handle
        push_u16(inst, 0);   // oi = hero (0)
        push_i32(inst, 160);
        push_i32(inst, 240);
        push_i16(inst, 0);
        push_i16(inst, 0);
        push_i16(inst, 0);
        push_i16(inst, 0);
        push_chunk(fr, 0x3338, inst);
        push_chunk(fr, 0x7F7F, {});
        push_chunk(cci, 0x3333, fr);
    }

    // CH_IMAGES (0x6666): 1 zlib-compressed 4x4 RGBA image (id=1)
    {
        std::vector<uint8_t> raw(4 * 4 * 4, 0);
        for (int i = 0; i < 16; ++i) {
            raw[i * 4 + 0] = 255;
            raw[i * 4 + 1] = 80;
            raw[i * 4 + 2] = 20;
            raw[i * 4 + 3] = 255;
        }
        mz_ulong clen = mz_compressBound(mz_ulong(raw.size()));
        std::vector<uint8_t> comp(clen);
        int rc = mz_compress(comp.data(), &clen, raw.data(), mz_ulong(raw.size()));
        assert(rc == MZ_OK);
        comp.resize(clen);

        std::vector<uint8_t> imgs;
        push_u16(imgs, 0);
        push_u16(imgs, 1);  // count
        push_u16(imgs, 1);  // handle
        push_u16(imgs, 0);  // format RGBA8888
        push_u16(imgs, 0);  // flags
        push_u16(imgs, 4);  // w
        push_u16(imgs, 4);  // h
        push_i16(imgs, 2);  // hot_x
        push_i16(imgs, 4);  // hot_y
        push_i16(imgs, 2);  // act_x
        push_i16(imgs, 2);  // act_y
        push_u32(imgs, uint32_t(comp.size()));
        imgs.insert(imgs.end(), comp.begin(), comp.end());
        push_chunk(cci, 0x6666, imgs);
    }

    // CH_SOUNDS (0x6668): 1 minimal RIFF/WAVE sound (id=0)
    {
        std::vector<uint8_t> wav(44, 0);
        std::memcpy(wav.data(), "RIFF", 4);
        std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
        std::memcpy(wav.data() + 36, "data", 4);
        std::vector<uint8_t> snds;
        push_u16(snds, 0);
        push_u16(snds, 1);   // count
        push_u16(snds, 0);   // handle
        push_u16(snds, 4);   // name len
        push_str(snds, "beep", false);
        push_u32(snds, 100);
        push_u32(snds, uint32_t(wav.size()));
        snds.insert(snds.end(), wav.begin(), wav.end());
        push_chunk(cci, 0x6668, snds);
    }

    push_chunk(cci, 0x7F7F, {});
    return cci;
}

void test_cgbi_uncrush() {
    // Construct a synthetic 2x1 CgBI PNG (raw deflate, premultiplied BGRA) and verify uncrushing
    std::vector<uint8_t> scanlines = {
        0,                  // filter None
        40, 80, 120, 255,   // pixel 0: B=40, G=80, R=120, A=255 -> R=120, G=80, B=40, A=255
        0, 64, 128, 128     // pixel 1: B=0, G=64, R=128, A=128 -> R=255, G~128, B=0, A=128
    };
    size_t comp_len = 0;
    // Raw deflate (TDEFL_WRITE_ZLIB_HEADER NOT set -> flags=0)
    void* comp = tdefl_compress_mem_to_heap(scanlines.data(), scanlines.size(), &comp_len, TDEFL_DEFAULT_MAX_PROBES);
    assert(comp != nullptr && comp_len > 0);
    std::vector<uint8_t> idat(static_cast<const uint8_t*>(comp), static_cast<const uint8_t*>(comp) + comp_len);
    mz_free(comp);

    std::vector<uint8_t> cgbi_png = {137, 80, 78, 71, 13, 10, 26, 10};
    push_png_chunk(cgbi_png, "CgBI", {0x50, 0x00, 0x20, 0x02});
    std::vector<uint8_t> ihdr;
    push_be32(ihdr, 2);
    push_be32(ihdr, 1);
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    push_png_chunk(cgbi_png, "IHDR", ihdr);
    push_png_chunk(cgbi_png, "IDAT", idat);
    push_png_chunk(cgbi_png, "IEND", {});

    assert(pb::is_apple_cgbi_png(cgbi_png));
    std::vector<uint8_t> std_png;
    bool ok = pb::uncrush_apple_png(cgbi_png, std_png);
    assert(ok);
    assert(!pb::is_apple_cgbi_png(std_png));
    assert(std_png.size() > 24 && std::memcmp(std_png.data() + 12, "IHDR", 4) == 0);
}

}  // namespace

int main() {
    test_cgbi_uncrush();

    fs::path tmp = fs::temp_directory_path() / "pbdump_smoke_work";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    fs::path cci_path = tmp / "synthetic.cci";
    fs::path out_dir = tmp / "out";

    auto cci = make_synthetic_cci();
    {
        std::ofstream f(cci_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(cci.data()), std::streamsize(cci.size()));
    }

    std::string cmd = std::string(PBDUMP_BIN) + " \"" + cci_path.string() + "\" \"" + out_dir.string() + "\"";
    int rc = std::system(cmd.c_str());
    assert(rc == 0);

    assert(fs::exists(out_dir / "images/bank/img_0001.png"));
    assert(fs::exists(out_dir / "images/objects/hero/hero_a0_d0_f00.png"));
    assert(fs::exists(out_dir / "sounds/000_beep.wav"));
    assert(fs::exists(out_dir / "data/app_header.json"));
    assert(fs::exists(out_dir / "data/objects.json"));
    assert(fs::exists(out_dir / "data/sounds.json"));
    assert(fs::exists(out_dir / "data/frames_layouts.json"));
    assert(fs::exists(out_dir / "layouts/frame_00_test_stage.json"));

    fs::remove_all(tmp);
    std::printf("pbdump smoke test passed!\n");
    return 0;
}
