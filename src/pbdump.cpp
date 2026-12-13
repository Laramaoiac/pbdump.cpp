// pbdump: standalone extractor and inspector for Clickteam Fusion / MMF2 iOS packages (.cci / .ccn / .ipa).
// Exports all image bank PNGs, per-object/counter frames, orphan images, uncrushed bundle PNGs,
// native WAV/MP3/OGG sounds, GLSL shaders, ink effects, scene layouts, JSON/TSV catalogs, and events.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "core/cgbi.hpp"
#include "core/cci_parser.hpp"
#include "core/names.hpp"
#include "core/package.hpp"

namespace fs = std::filesystem;

namespace {

bool write_bytes(const fs::path& p, const uint8_t* data, size_t size) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    if (size > 0) f.write(reinterpret_cast<const char*>(data), std::streamsize(size));
    return bool(f);
}

bool write_text(const fs::path& p, const std::string& text) {
    return write_bytes(p, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

std::string sanitize_name(const std::string& s, const std::string& fallback = "unnamed") {
    std::string out;
    out.reserve(s.size());
    bool last_us = false;
    for (unsigned char ch : s) {
        if (std::isalnum(ch)) {
            out += char(ch);
            last_us = false;
        } else {
            if (!last_us && !out.empty()) {
                out += '_';
                last_us = true;
            }
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? fallback : out;
}

std::string pad_num(int v, int width) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%0*d", width, v);
    return buf;
}

std::string json_esc(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += char(c);
                }
        }
    }
    out += '"';
    return out;
}

std::string json_float(double v) {
    if (!std::isfinite(v)) return "0";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

std::string colorref_hex(uint32_t c) {
    uint32_t r = c & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = (c >> 16) & 0xFFu;
    char buf[16];
    std::snprintf(buf, sizeof buf, "#%02X%02X%02X", r, g, b);
    return buf;
}

std::string argb_hex(uint32_t c) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%08X", c);
    return buf;
}

std::string decode_ink_mode(uint32_t ink_effect, uint32_t ink_param) {
    uint32_t mode = ink_effect & 0xFFFu;
    bool has_rgba = (ink_effect & 0x1000u) != 0;
    std::string name;
    if (mode == 0) name = has_rgba ? "rgba_coef" : "none";
    else if (mode == 1) name = "semi_transparent";
    else if (mode == 2) name = "invert";
    else if (mode == 9) name = has_rgba ? "rgba_coef_add" : "add";
    else if (mode == 10) name = "mono";
    else if (mode == 13) name = "alpha_blend";
    else name = "effect_" + std::to_string(mode);
    if (has_rgba && mode != 0 && mode != 9) name += "+rgba_coef";
    (void)ink_param;
    return name;
}

std::string detect_sound_ext(const uint8_t* d, size_t sz) {
    if (sz >= 12 && std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WAVE", 4) == 0) return ".wav";
    if (sz >= 3 && std::memcmp(d, "ID3", 3) == 0) return ".mp3";
    if (sz >= 2 && d[0] == 0xFF && (d[1] & 0xE0) == 0xE0) return ".mp3";
    if (sz >= 4 && std::memcmp(d, "OggS", 4) == 0) return ".ogg";
    if (sz >= 8 && std::memcmp(d + 4, "ftyp", 4) == 0) return ".m4a";
    if (sz >= 4 && std::memcmp(d, "FORM", 4) == 0) return ".aiff";
    return ".bin";
}

// Event decompilation helpers (mirrors pbinfo formatting in English)
std::string ev_obj_name(const pb::Game& g, int oi) {
    if (oi & 0x8000) return "qualif" + std::to_string(oi & 0x7FFF);
    const pb::ObjectDef* o = g.object(oi);
    return o ? o->name : ("oi" + std::to_string(oi));
}

std::string ev_expr_str(const pb::Game& g, const std::vector<pb::Expr>& ex) {
    std::string s;
    for (const auto& e : ex) {
        if (!s.empty()) s += ' ';
        if (e.type == -1 && e.num == 0) s += std::to_string(e.ival);
        else if (e.type == -1 && e.num == 23) s += json_float(e.dval);
        else if (e.type == -1 && e.num == 3) s += '"' + e.sval + '"';
        else if (e.type == -1 && (e.num == 24 || e.num == 50)) s += (e.num == 24 ? "GV" : "GS") + std::to_string(e.index);
        else if (e.type == -1 && e.num == -1) s += '(';
        else if (e.type == -1 && e.num == -2) s += ')';
        else if (e.type == -1 && e.num == -3) s += ',';
        else if (e.type == 0) {
            static const char* ops[] = {"?", "+", "-", "*", "/", "mod", "pow", "and", "or", "xor"};
            s += (e.num >= 0 && e.num / 2 <= 9) ? ops[e.num / 2] : "op?";
        } else {
            s += pb::item_name(pb::ItemKind::Expression, e.type, e.num);
            if (e.type >= 2) s += "[" + ev_obj_name(g, e.oi) + "]";
            if (e.num == 16 || e.num == 19) s += "#" + std::to_string(e.index);
        }
    }
    return s;
}

std::string ev_param_str(const pb::Game& g, const pb::Param& p) {
    static const char* cmp[] = {"==", "!=", "<=", "<", ">=", ">"};
    if (!p.expr.empty()) {
        std::string c = (p.code == 23 || p.code == 46) && p.comparison >= 0 && p.comparison < 6
                            ? std::string(cmp[p.comparison]) + " "
                            : "";
        return c + ev_expr_str(g, p.expr);
    }
    switch (p.code) {
        case pb::P_OBJECT: return "obj " + ev_obj_name(g, p.oi);
        case pb::P_CREATE:
        case pb::P_SHOOT:
            return "create " + ev_obj_name(g, p.oi) + " @(" + std::to_string(p.pos.x) + "," +
                   std::to_string(p.pos.y) + ") parent=" +
                   (p.pos.type_parent ? ev_obj_name(g, p.pos.oi_parent) : std::string("frame")) +
                   " layer=" + std::to_string(p.pos.layer);
        case pb::P_POSITION:
        case pb::P_NEWPOSITION:
            return "pos (" + std::to_string(p.pos.x) + "," + std::to_string(p.pos.y) + ") parent=" +
                   (p.pos.type_parent ? ev_obj_name(g, p.pos.oi_parent) : std::string("frame"));
        case pb::P_SAMPLE:
        case pb::P_CNDSAMPLE:
            return "sample " + std::to_string(p.i0) + " '" + p.str + "'";
        case pb::P_GROUPTITLE:
            return "group '" + p.str + "' id=" + std::to_string(p.i1) + " flags=" + std::to_string(p.i0);
        case pb::P_GROUPPOINTER:
            return "group id=" + std::to_string(p.i1) + " ptr=" + std::to_string(p.i0);
        case pb::P_TIME:
        case pb::P_EVERY:
            return std::to_string(p.i0) + "ms";
        case pb::P_ZONE:
            return "zone(" + std::to_string(p.i0) + "," + std::to_string(p.i1) + ")-(" +
                   std::to_string(p.i2) + "," + std::to_string(p.comparison) + ")";
        case pb::P_EXTENSION:
            return "ext data " + std::to_string(p.raw.size()) + "b";
        default:
            return "p" + std::to_string(p.code) + "=" + std::to_string(p.i0) +
                   (p.str.empty() ? "" : " '" + p.str + "'");
    }
}

std::string dump_frame_events_text(const pb::Game& g, const pb::FrameDef& f) {
    std::ostringstream oss;
    char hdr[16];
    for (size_t i = 0; i < f.events.groups.size(); ++i) {
        const auto& gr = f.events.groups[i];
        std::snprintf(hdr, sizeof hdr, "%04x", gr.flags);
        oss << "#" << i << " flags=" << hdr << " @" << gr.offset << "\n";
        for (const auto* list : {&gr.conditions, &gr.actions}) {
            bool cond = (list == &gr.conditions);
            for (const auto& it : *list) {
                oss << "   " << (cond ? "?" : "!") << " " << (cond && it.negated() ? "NOT " : "")
                    << pb::item_name(cond ? pb::ItemKind::Condition : pb::ItemKind::Action, it.type, it.num);
                if (it.type >= 2) oss << " [" << ev_obj_name(g, it.oi) << "]";
                for (const auto& p : it.params) oss << " | " << ev_param_str(g, p);
                oss << "\n";
            }
        }
    }
    return oss.str();
}

int first_valid_image_for_object(const pb::Game& g, const pb::ObjectDef& o) {
    for (const auto& a : o.anims) {
        if (!a.present) continue;
        // Prefer dir 0 (right) if present, then any dir
        for (int pass = 0; pass < 2; ++pass) {
            for (int d = 0; d < 32; ++d) {
                if (pass == 0 && d != 0) continue;
                const auto& ad = a.dirs[size_t(d)];
                if (ad.present && !ad.frames.empty()) {
                    for (uint16_t fid : ad.frames) {
                        if (g.images.count(fid)) return int(fid);
                    }
                }
            }
        }
    }
    for (uint16_t fid : o.counter_frames) {
        if (g.images.count(fid)) return int(fid);
    }
    return -1;
}

const char* counter_display_name(int d) {
    switch (d) {
        case 0: return "hidden";
        case 1: return "numbers";
        case 2: return "vertical_bar";
        case 3: return "horizontal_bar";
        case 4: return "animation";
        case 5: return "text";
        default: return "unknown";
    }
}

void print_usage() {
    std::fprintf(stderr,
        "Usage: pbdump <input.cci|input.ccn|input.ipa> <output_dir> [options]\n"
        "Options:\n"
        "  --app-dir <path>         Path to an unpacked iOS .app bundle directory (extracts .vsh/.fsh shaders & uncrushes PNGs)\n"
        "  --filter <o1,o2,...>     Only export per-object frames for matching object names (image bank & metadata still export)\n"
        "  --rgba                   Also write raw decoded RGBA8888 buffers alongside PNGs\n");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 2;
    }
    std::string input_path = argv[1];
    fs::path out_dir = argv[2];
    std::string app_dir;
    std::set<std::string> filter_objs;
    bool dump_rgba = false;

    for (int i = 3; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--app-dir" && i + 1 < argc) {
            app_dir = argv[++i];
        } else if (arg == "--filter" && i + 1 < argc) {
            std::stringstream ss(argv[++i]);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                if (!tok.empty()) filter_objs.insert(tok);
            }
        } else if (arg == "--rgba") {
            dump_rgba = true;
        } else if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else {
            std::fprintf(stderr, "Unknown option: %s\n", arg.c_str());
            return 2;
        }
    }

    try {
        pb::PackageInfo pkg = pb::open_package(input_path);
        if (!app_dir.empty()) pb::collect_app_dir_extras(app_dir, pkg);
        auto g = pb::load_game(std::move(pkg.game_data));

        fs::create_directories(out_dir / "images/bank");
        fs::create_directories(out_dir / "images/objects");
        fs::create_directories(out_dir / "images/counters");
        fs::create_directories(out_dir / "images/orphans");
        fs::create_directories(out_dir / "images/bundle");
        fs::create_directories(out_dir / "sounds");
        fs::create_directories(out_dir / "shaders/glsl");
        fs::create_directories(out_dir / "data");
        fs::create_directories(out_dir / "layouts");
        fs::create_directories(out_dir / "events");

        // Build unique collision-free slugs for all objects
        std::map<int, std::string> obj_slug;
        std::map<std::string, int> slug_counts;
        for (const auto& [h, o] : g->objects) {
            std::string s = sanitize_name(o.name, "obj_" + std::to_string(h));
            if (slug_counts[s]++ > 0) s += "_h" + std::to_string(h);
            obj_slug[h] = s;
        }

        // 1. Track which image IDs are referenced by objects / counters
        std::map<int, std::vector<std::string>> img_refs;
        for (const auto& [h, o] : g->objects) {
            for (size_t ai = 0; ai < o.anims.size(); ++ai) {
                for (size_t di = 0; di < 32; ++di) {
                    const auto& ad = o.anims[ai].dirs[di];
                    if (!ad.present) continue;
                    for (size_t fi = 0; fi < ad.frames.size(); ++fi) {
                        int iid = ad.frames[fi];
                        img_refs[iid].push_back(o.name + ":a" + std::to_string(ai) + ":d" + std::to_string(di) + ":f" + std::to_string(fi));
                    }
                }
            }
            for (size_t ci = 0; ci < o.counter_frames.size(); ++ci) {
                uint16_t fid = o.counter_frames[ci];
                if (fid != 0xFFFF && g->images.count(fid)) {
                    img_refs[fid].push_back(o.name + ":counter_f" + std::to_string(ci));
                }
            }
        }

        // 2. Decode & encode every image in CH_IMAGES once as standard RGBA PNG
        std::map<int, std::vector<uint8_t>> encoded_pngs;
        std::set<int> failed_images;
        std::ostringstream img_tsv, img_json;
        img_tsv << "image_id\tformat\tflags\twidth\theight\thot_x\thot_y\tact_x\tact_y\tcsize\toffset\torphan\tref_count\n";
        img_json << "[\n";
        size_t img_idx = 0, orphan_count = 0;
        std::vector<int> orphan_ids;

        for (const auto& [id, im] : g->images) {
            std::vector<uint8_t> rgba;
            if (!g->decode_image(im, rgba)) {
                failed_images.insert(id);
            } else {
                std::vector<uint8_t> png = pb::encode_rgba_png(rgba.data(), im.width, im.height);
                if (!png.empty()) {
                    std::string fname = "img_" + pad_num(id, 4) + ".png";
                    write_bytes(out_dir / "images/bank" / fname, png.data(), png.size());
                    if (dump_rgba) {
                        write_bytes(out_dir / "images/rgba" / ("img_" + pad_num(id, 4) + ".rgba"), rgba.data(), rgba.size());
                    }
                    encoded_pngs[id] = std::move(png);
                } else {
                    failed_images.insert(id);
                }
            }
            bool is_orphan = (img_refs.find(id) == img_refs.end());
            if (is_orphan) {
                ++orphan_count;
                orphan_ids.push_back(id);
                auto pit = encoded_pngs.find(id);
                if (pit != encoded_pngs.end()) {
                    write_bytes(out_dir / "images/orphans" / ("img_" + pad_num(id, 4) + ".png"), pit->second.data(), pit->second.size());
                }
            }
            const auto& refs = img_refs[id];
            img_tsv << id << '\t' << im.format << '\t' << im.flags << '\t' << im.width << '\t' << im.height << '\t'
                    << im.hot_x << '\t' << im.hot_y << '\t' << im.act_x << '\t' << im.act_y << '\t'
                    << im.csize << '\t' << im.offset << '\t' << (is_orphan ? 1 : 0) << '\t' << refs.size() << '\n';
            if (img_idx++ > 0) img_json << ",\n";
            img_json << "  {\"image_id\":" << id << ",\"format\":" << im.format << ",\"flags\":" << im.flags
                     << ",\"width\":" << im.width << ",\"height\":" << im.height
                     << ",\"hot_x\":" << im.hot_x << ",\"hot_y\":" << im.hot_y
                     << ",\"act_x\":" << im.act_x << ",\"act_y\":" << im.act_y
                     << ",\"compressed_bytes\":" << im.csize << ",\"offset\":" << im.offset
                     << ",\"orphan\":" << (is_orphan ? "true" : "false") << ",\"referenced_by\":[";
            for (size_t ri = 0; ri < refs.size(); ++ri) {
                if (ri > 0) img_json << ',';
                img_json << json_esc(refs[ri]);
            }
            img_json << "]}";
        }
        img_json << "\n]\n";
        write_text(out_dir / "data/image_bank.tsv", img_tsv.str());
        write_text(out_dir / "data/image_bank.json", img_json.str());

        std::ostringstream orph_json;
        orph_json << "[\n";
        for (size_t i = 0; i < orphan_ids.size(); ++i) {
            const auto& im = g->images.at(orphan_ids[i]);
            if (i > 0) orph_json << ",\n";
            orph_json << "  {\"image_id\":" << im.handle << ",\"file\":" << json_esc("images/orphans/img_" + pad_num(im.handle, 4) + ".png")
                      << ",\"width\":" << im.width << ",\"height\":" << im.height
                      << ",\"hot_x\":" << im.hot_x << ",\"hot_y\":" << im.hot_y << "}";
        }
        orph_json << "\n]\n";
        write_text(out_dir / "data/unreferenced_images.json", orph_json.str());

        // 3. Export per-object animation frames + counter frames
        std::ostringstream anim_tsv, cnt_tsv;
        anim_tsv << "object_name\tobject_slug\thandle\tanim\tdir\tframe_idx\timage_id\twidth\theight\thot_x\thot_y\tact_x\tact_y\tmin_speed\tmax_speed\trepeat\tback_to\n";
        cnt_tsv << "object_name\tobject_slug\thandle\tobj_type\tdisplay_type\tframe_idx\timage_id\twidth\theight\thot_x\thot_y\n";
        size_t anim_frame_files = 0, counter_frame_files = 0;

        for (const auto& [h, o] : g->objects) {
            if (!filter_objs.empty() && !filter_objs.count(o.name)) continue;
            const std::string& slug = obj_slug.at(h);
            for (size_t ai = 0; ai < o.anims.size(); ++ai) {
                for (size_t di = 0; di < 32; ++di) {
                    const auto& d = o.anims[ai].dirs[di];
                    if (!d.present) continue;
                    for (size_t fi = 0; fi < d.frames.size(); ++fi) {
                        int iid = d.frames[fi];
                        auto im_it = g->images.find(iid);
                        if (im_it == g->images.end()) continue;
                        const auto& im = im_it->second;
                        anim_tsv << o.name << '\t' << slug << '\t' << h << '\t' << ai << '\t' << di << '\t' << fi << '\t'
                                 << iid << '\t' << im.width << '\t' << im.height << '\t' << im.hot_x << '\t' << im.hot_y << '\t'
                                 << im.act_x << '\t' << im.act_y << '\t' << int(d.min_speed) << '\t' << int(d.max_speed) << '\t'
                                 << d.repeat << '\t' << d.back_to << '\n';
                        auto pit = encoded_pngs.find(iid);
                        if (pit != encoded_pngs.end()) {
                            std::string fn = slug + "_a" + std::to_string(ai) + "_d" + std::to_string(di) + "_f" + pad_num(int(fi), 2) + ".png";
                            write_bytes(out_dir / "images/objects" / slug / fn, pit->second.data(), pit->second.size());
                            ++anim_frame_files;
                        }
                    }
                }
            }
            if ((o.type == pb::OBJ_COUNTER || o.type == pb::OBJ_SCORE || o.type == pb::OBJ_LIVES) && !o.counter_frames.empty()) {
                for (size_t fi = 0; fi < o.counter_frames.size(); ++fi) {
                    uint16_t iid = o.counter_frames[fi];
                    if (iid == 0xFFFF) continue;
                    auto im_it = g->images.find(iid);
                    if (im_it == g->images.end()) continue;
                    const auto& im = im_it->second;
                    cnt_tsv << o.name << '\t' << slug << '\t' << h << '\t' << o.type << '\t'
                            << counter_display_name(o.counter_display) << '\t' << fi << '\t' << iid << '\t'
                            << im.width << '\t' << im.height << '\t' << im.hot_x << '\t' << im.hot_y << '\n';
                    auto pit = encoded_pngs.find(iid);
                    if (pit != encoded_pngs.end()) {
                        std::string fn = slug + "_f" + pad_num(int(fi), 2) + ".png";
                        write_bytes(out_dir / "images/counters" / slug / fn, pit->second.data(), pit->second.size());
                        ++counter_frame_files;
                    }
                }
            }
        }
        write_text(out_dir / "data/animations_manifest.tsv", anim_tsv.str());
        write_text(out_dir / "data/counter_frames.tsv", cnt_tsv.str());

        // 4. Bundle shaders and uncrushed bundle PNGs
        size_t uncrushed_count = 0, bundle_png_ok = 0;
        for (const auto& sf : pkg.shaders) {
            write_bytes(out_dir / "shaders/glsl" / sf.name, sf.data.data(), sf.data.size());
        }
        for (const auto& pf : pkg.bundle_pngs) {
            if (pb::is_apple_cgbi_png(pf.data)) ++uncrushed_count;
            std::vector<uint8_t> out_png;
            if (pb::uncrush_apple_png(pf.data, out_png)) {
                write_bytes(out_dir / "images/bundle" / pf.name, out_png.data(), out_png.size());
                ++bundle_png_ok;
            } else {
                write_bytes(out_dir / "images/bundle" / pf.name, pf.data.data(), pf.data.size());
                g->warnings.push_back("bundle PNG uncrush fallback raw copy: " + pf.name);
            }
        }
        if (!pkg.icon.empty()) {
            if (pkg.icon_ext == "png") {
                std::vector<uint8_t> out_png;
                if (pb::uncrush_apple_png(pkg.icon, out_png)) {
                    write_bytes(out_dir / "images/bundle/iTunesArtwork.png", out_png.data(), out_png.size());
                } else {
                    write_bytes(out_dir / "images/bundle/iTunesArtwork.png", pkg.icon.data(), pkg.icon.size());
                }
            } else {
                write_bytes(out_dir / ("images/bundle/iTunesArtwork." + pkg.icon_ext), pkg.icon.data(), pkg.icon.size());
            }
        }

        // 5. Sounds extraction (100% CH_SOUNDS)
        std::ostringstream snd_tsv, snd_json;
        snd_tsv << "handle\tname\text\tduration_ms\tbytes\toffset\tfile\n";
        snd_json << "[\n";
        size_t snd_idx = 0;
        for (const auto& [h, s] : g->sounds) {
            const uint8_t* sd = (s.offset + s.size <= g->buf.size()) ? (g->buf.data() + s.offset) : nullptr;
            std::string ext = sd ? detect_sound_ext(sd, s.size) : ".bin";
            std::string fn = pad_num(h, 3) + "_" + sanitize_name(s.name, "sound") + ext;
            if (sd) write_bytes(out_dir / "sounds" / fn, sd, s.size);
            snd_tsv << h << '\t' << s.name << '\t' << ext << '\t' << s.duration_ms << '\t' << s.size << '\t' << s.offset << "\tsounds/" << fn << '\n';
            if (snd_idx++ > 0) snd_json << ",\n";
            snd_json << "  {\"handle\":" << h << ",\"name\":" << json_esc(s.name) << ",\"ext\":" << json_esc(ext)
                     << ",\"duration_ms\":" << s.duration_ms << ",\"bytes\":" << s.size << ",\"offset\":" << s.offset
                     << ",\"file\":" << json_esc("sounds/" + fn) << "}";
        }
        snd_json << "\n]\n";
        write_text(out_dir / "data/sounds.tsv", snd_tsv.str());
        write_text(out_dir / "data/sounds.json", snd_json.str());

        // 6. Runtime visual effect / ink action scanner across all frames
        // Tracks per-object runtime visual modifier action counts
        std::map<std::string, std::map<std::string, int>> rt_visual_ops;
        std::set<std::string> visual_action_names = {
            "SetAlphaCoefficient", "SetRGBCoefficient", "SetScale", "SetXScale",
            "SetYScale", "SetAngle", "FlashDuring"
        };
        for (size_t fi = 0; fi < g->frames.size(); ++fi) {
            const auto& f = g->frames[fi];
            for (const auto& gr : f.events.groups) {
                for (const auto& act : gr.actions) {
                    if (act.type < 2) continue;
                    std::string aname = pb::item_name(pb::ItemKind::Action, act.type, act.num);
                    size_t dot = aname.find('.');
                    std::string short_name = (dot == std::string::npos) ? aname : aname.substr(dot + 1);
                    if (visual_action_names.count(short_name)) {
                        rt_visual_ops[ev_obj_name(*g, act.oi)][short_name]++;
                    }
                }
            }
            // Write frame event dump
            write_text(out_dir / "events" / ("events_f" + pad_num(int(fi), 2) + ".txt"),
                       dump_frame_events_text(*g, f));
        }

        // 7. Objects catalog (objects.tsv & objects.json) + shaders_and_ink_effects.json
        std::ostringstream obj_tsv, obj_json, sh_json;
        obj_tsv << "handle\tname\tslug\ttype\ttype_name\tink_effect\tink_mode\tink_param\tvisible_at_start\tcreate_at_start\tanims_size\tmovements_count\tbase_image_id\n";
        obj_json << "[\n";
        size_t obj_idx = 0;

        for (const auto& [h, o] : g->objects) {
            int base_img = first_valid_image_for_object(*g, o);
            std::string imode = decode_ink_mode(o.ink_effect, o.ink_param);
            obj_tsv << h << '\t' << o.name << '\t' << obj_slug.at(h) << '\t' << o.type << '\t'
                    << pb::object_type_name(o.type) << '\t' << o.ink_effect << '\t' << imode << '\t'
                    << argb_hex(o.ink_param) << '\t' << (o.visible_at_start() ? 1 : 0) << '\t'
                    << (o.create_at_start() ? 1 : 0) << '\t' << o.anims.size() << '\t'
                    << o.movements.size() << '\t' << base_img << '\n';

            if (obj_idx++ > 0) obj_json << ",\n";
            obj_json << "  {\"handle\":" << h << ",\"name\":" << json_esc(o.name) << ",\"slug\":" << json_esc(obj_slug.at(h))
                     << ",\"type\":" << o.type << ",\"type_name\":" << json_esc(pb::object_type_name(o.type))
                     << ",\"identifier\":" << json_esc(o.identifier)
                     << ",\"flags\":" << o.flags << ",\"oe_flags\":" << o.oe_flags << ",\"flags2\":" << o.flags2 << ",\"prefs\":" << o.prefs
                     << ",\"visible_at_start\":" << (o.visible_at_start() ? "true" : "false")
                     << ",\"create_at_start\":" << (o.create_at_start() ? "true" : "false")
                     << ",\"neverkill\":" << ((o.oe_flags & 0x2000u) ? "true" : "false")
                     << ",\"ink_effect\":" << o.ink_effect << ",\"ink_mode\":" << json_esc(imode)
                     << ",\"ink_param\":" << o.ink_param << ",\"ink_param_hex\":" << json_esc(argb_hex(o.ink_param))
                     << ",\"base_image_id\":" << base_img
                     << ",\"qualifiers\":[";
            for (size_t qi = 0; qi < o.qualifiers.size(); ++qi) {
                if (qi > 0) obj_json << ',';
                obj_json << o.qualifiers[qi];
            }
            obj_json << "],\"initial_values\":{";
            bool first_v = true;
            for (size_t vi = 0; vi < o.values.size(); ++vi) {
                if (o.values[vi] == 0) continue;
                if (!first_v) obj_json << ',';
                first_v = false;
                char lbl[8];
                std::snprintf(lbl, sizeof lbl, "%c", char('A' + (vi < 26 ? vi : 25)));
                obj_json << json_esc(vi < 26 ? std::string(lbl) : ("V" + std::to_string(vi))) << ":" << o.values[vi];
            }
            obj_json << "},\"initial_strings\":[";
            for (size_t si = 0; si < o.strings.size(); ++si) {
                if (si > 0) obj_json << ',';
                obj_json << json_esc(o.strings[si]);
            }
            obj_json << "],\"movements\":[";
            for (size_t mi = 0; mi < o.movements.size(); ++mi) {
                const auto& m = o.movements[mi];
                if (mi > 0) obj_json << ',';
                obj_json << "{\"type\":" << m.type << ",\"module\":" << json_esc(m.module)
                         << ",\"move_at_start\":" << (m.move_at_start ? "true" : "false")
                         << ",\"dirs_at_start\":" << m.dirs_at_start << ",\"params\":[";
                for (size_t pi = 0; pi < m.v.size(); ++pi) {
                    if (pi > 0) obj_json << ',';
                    obj_json << m.v[pi];
                }
                obj_json << "],\"path_steps\":[";
                for (size_t si = 0; si < m.steps.size(); ++si) {
                    const auto& st = m.steps[si];
                    if (si > 0) obj_json << ',';
                    obj_json << "{\"speed\":" << int(st.speed) << ",\"dir\":" << int(st.direction)
                             << ",\"dx\":" << st.dx << ",\"dy\":" << st.dy
                             << ",\"length\":" << st.length << ",\"pause\":" << st.pause
                             << ",\"name\":" << json_esc(st.name) << "}";
                }
                obj_json << "]}";
            }
            obj_json << "]";
            if (o.type == pb::OBJ_COUNTER || o.type == pb::OBJ_SCORE || o.type == pb::OBJ_LIVES) {
                obj_json << ",\"counter\":{\"init\":" << o.counter_init << ",\"min\":" << o.counter_min
                         << ",\"max\":" << o.counter_max << ",\"w\":" << o.counter_w << ",\"h\":" << o.counter_h
                         << ",\"display\":" << json_esc(counter_display_name(o.counter_display))
                         << ",\"fill\":" << o.counter_fill << ",\"color1\":" << json_esc(colorref_hex(o.counter_color1))
                         << ",\"color2\":" << json_esc(colorref_hex(o.counter_color2))
                         << ",\"vgradient\":" << (o.counter_vgradient ? "true" : "false")
                         << ",\"frames\":[";
                for (size_t fi = 0; fi < o.counter_frames.size(); ++fi) {
                    if (fi > 0) obj_json << ',';
                    obj_json << o.counter_frames[fi];
                }
                obj_json << "]}";
            }
            if (o.type == pb::OBJ_TEXT) {
                obj_json << ",\"text_box\":{\"w\":" << o.text_w << ",\"h\":" << o.text_h << ",\"paragraphs\":[";
                for (size_t pi = 0; pi < o.paragraphs.size(); ++pi) {
                    const auto& tp = o.paragraphs[pi];
                    if (pi > 0) obj_json << ',';
                    obj_json << "{\"font\":" << tp.font << ",\"flags\":" << tp.flags
                             << ",\"color\":" << json_esc(colorref_hex(tp.color))
                             << ",\"text\":" << json_esc(tp.text) << "}";
                }
                obj_json << "]}";
            }
            obj_json << "}";
        }
        obj_json << "\n]\n";
        write_text(out_dir / "data/objects.tsv", obj_tsv.str());
        write_text(out_dir / "data/objects.json", obj_json.str());

        sh_json << "{\n  \"glsl_shaders\":[\n";
        for (size_t i = 0; i < pkg.shaders.size(); ++i) {
            if (i > 0) sh_json << ",\n";
            sh_json << "    {\"name\":" << json_esc(pkg.shaders[i].name)
                    << ",\"bytes\":" << pkg.shaders[i].data.size()
                    << ",\"file\":" << json_esc("shaders/glsl/" + pkg.shaders[i].name) << "}";
        }
        sh_json << "\n  ],\n  \"objects_with_effects\":[\n";
        bool first_sh = true;
        for (const auto& [h, o] : g->objects) {
            uint32_t low = o.ink_effect & 0xFFFFu;
            auto rtit = rt_visual_ops.find(o.name);
            if (low == 0 && rtit == rt_visual_ops.end()) continue;
            if (!first_sh) sh_json << ",\n";
            first_sh = false;
            sh_json << "    {\"handle\":" << h << ",\"name\":" << json_esc(o.name)
                    << ",\"slug\":" << json_esc(obj_slug.at(h))
                    << ",\"ink_effect\":" << o.ink_effect << ",\"ink_mode\":" << json_esc(decode_ink_mode(o.ink_effect, o.ink_param))
                    << ",\"ink_param\":" << o.ink_param << ",\"ink_param_hex\":" << json_esc(argb_hex(o.ink_param))
                    << ",\"base_image_id\":" << first_valid_image_for_object(*g, o)
                    << ",\"runtime_actions\":{";
            if (rtit != rt_visual_ops.end()) {
                bool fr = true;
                for (const auto& [act_name, cnt] : rtit->second) {
                    if (!fr) sh_json << ',';
                    fr = false;
                    sh_json << json_esc(act_name) << ":" << cnt;
                }
            }
            sh_json << "}}";
        }
        sh_json << "\n  ]\n}\n";
        write_text(out_dir / "data/shaders_and_ink_effects.json", sh_json.str());

        // 8. Scene layouts (frames_layouts.json + layouts/frame_<2d>_<slug>.json)
        std::ostringstream all_lay;
        all_lay << "[\n";
        for (size_t fi = 0; fi < g->frames.size(); ++fi) {
            const auto& f = g->frames[fi];
            std::string fslug = sanitize_name(f.name, "frame_" + std::to_string(fi));
            std::ostringstream fj;
            fj << "{\n"
               << "  \"frame_index\":" << fi << ",\n"
               << "  \"frame_handle\":" << (fi < g->frame_handles.size() ? int(g->frame_handles[fi]) : int(fi)) << ",\n"
               << "  \"name\":" << json_esc(f.name) << ",\n"
               << "  \"slug\":" << json_esc(fslug) << ",\n"
               << "  \"width\":" << f.width << ",\"height\":" << f.height << ",\n"
               << "  \"background_hex\":" << json_esc(colorref_hex(f.background)) << ",\"flags\":" << f.flags << ",\n"
               << "  \"mvt_timer_base\":" << f.mvt_timer_base << ",\n"
               << "  \"virtual_rect\":{\"x1\":" << f.vx1 << ",\"y1\":" << f.vy1 << ",\"x2\":" << f.vx2 << ",\"y2\":" << f.vy2 << "},\n"
               << "  \"event_groups_count\":" << f.events.groups.size() << ",\n"
               << "  \"layers\":[\n";
            for (size_t li = 0; li < f.layers.size(); ++li) {
                const auto& l = f.layers[li];
                if (li > 0) fj << ",\n";
                fj << "    {\"index\":" << li << ",\"name\":" << json_esc(l.name)
                   << ",\"flags\":" << l.flags << ",\"x_coef\":" << json_float(l.x_coef)
                   << ",\"y_coef\":" << json_float(l.y_coef) << "}";
            }
            fj << "\n  ],\n  \"instances\":[\n";
            for (size_t ii = 0; ii < f.instances.size(); ++ii) {
                const auto& in = f.instances[ii];
                const pb::ObjectDef* od = g->object(in.oi);
                int img_id = od ? first_valid_image_for_object(*g, *od) : -1;
                auto im_it = img_id >= 0 ? g->images.find(img_id) : g->images.end();
                int iw = im_it != g->images.end() ? im_it->second.width : 0;
                int ih = im_it != g->images.end() ? im_it->second.height : 0;
                int hx = im_it != g->images.end() ? im_it->second.hot_x : 0;
                int hy = im_it != g->images.end() ? im_it->second.hot_y : 0;
                bool vis = od ? od->visible_at_start() : false;
                bool cr = od ? od->create_at_start() : false;
                bool spawned = (in.parent_type == 0 && cr);
                bool offscreen = (in.x < 0 || in.x >= f.width || in.y < 0 || in.y >= f.height);
                if (ii > 0) fj << ",\n";
                fj << "    {\"instance_handle\":" << in.handle << ",\"oi\":" << in.oi
                   << ",\"object_name\":" << json_esc(od ? od->name : ("oi_" + std::to_string(in.oi)))
                   << ",\"object_type\":" << (od ? od->type : -99)
                   << ",\"x\":" << in.x << ",\"y\":" << in.y << ",\"layer\":" << in.layer
                   << ",\"parent_type\":" << in.parent_type << ",\"parent_handle\":" << in.parent_handle
                   << ",\"visible_at_start\":" << (vis ? "true" : "false")
                   << ",\"create_at_start\":" << (cr ? "true" : "false")
                   << ",\"spawned_at_start\":" << (spawned ? "true" : "false")
                   << ",\"offscreen\":" << (offscreen ? "true" : "false")
                   << ",\"image_id\":" << img_id << ",\"w\":" << iw << ",\"h\":" << ih
                   << ",\"hot_x\":" << hx << ",\"hot_y\":" << hy << "}";
            }
            fj << "\n  ],\n  \"event_spawns\":[\n";
            std::set<std::string> seen_spawns;
            size_t sp_idx = 0;
            for (const auto& gr : f.events.groups) {
                for (const auto& act : gr.actions) {
                    for (const auto& p : act.params) {
                        if (p.code != pb::P_CREATE) continue;
                        std::string parent_nm = p.pos.type_parent ? ev_obj_name(*g, p.pos.oi_parent) : std::string("frame");
                        std::string k = std::to_string(p.oi) + "|" + std::to_string(p.pos.x) + "|" +
                                        std::to_string(p.pos.y) + "|" + std::to_string(p.pos.layer) + "|" + parent_nm;
                        if (!seen_spawns.insert(k).second) continue;
                        const pb::ObjectDef* cod = g->object(p.oi);
                        int img_id = cod ? first_valid_image_for_object(*g, *cod) : -1;
                        auto im_it = img_id >= 0 ? g->images.find(img_id) : g->images.end();
                        int iw = im_it != g->images.end() ? im_it->second.width : 0;
                        int ih = im_it != g->images.end() ? im_it->second.height : 0;
                        int hx = im_it != g->images.end() ? im_it->second.hot_x : 0;
                        int hy = im_it != g->images.end() ? im_it->second.hot_y : 0;
                        if (sp_idx++ > 0) fj << ",\n";
                        fj << "    {\"oi\":" << p.oi
                           << ",\"object_name\":" << json_esc(cod ? cod->name : ("oi_" + std::to_string(p.oi)))
                           << ",\"x\":" << p.pos.x << ",\"y\":" << p.pos.y
                           << ",\"layer\":" << p.pos.layer << ",\"parent\":" << json_esc(parent_nm)
                           << ",\"image_id\":" << img_id << ",\"w\":" << iw << ",\"h\":" << ih
                           << ",\"hot_x\":" << hx << ",\"hot_y\":" << hy << "}";
                    }
                }
            }
            fj << "\n  ]\n}\n";
            std::string ftext = fj.str();
            write_text(out_dir / "layouts" / ("frame_" + pad_num(int(fi), 2) + "_" + fslug + ".json"), ftext);
            if (fi > 0) all_lay << ",\n";
            all_lay << ftext;
        }
        all_lay << "\n]\n";
        write_text(out_dir / "data/frames_layouts.json", all_lay.str());

        // 9. App header metadata (app_header.json)
        std::ostringstream app_j;
        app_j << "{\n"
              << "  \"package_kind\":" << json_esc(pkg.kind) << ",\n"
              << "  \"display_name\":" << json_esc(pkg.display_name) << ",\n"
              << "  \"bundle_id\":" << json_esc(pkg.bundle_id) << ",\n"
              << "  \"version\":" << json_esc(pkg.version) << ",\n"
              << "  \"unicode\":" << (g->unicode ? "true" : "false") << ",\n"
              << "  \"runtime_version\":" << g->runtime_version << ",\n"
              << "  \"product_build\":" << g->product_build << ",\n"
              << "  \"logical_width\":" << g->width << ",\n"
              << "  \"logical_height\":" << g->height << ",\n"
              << "  \"frame_rate\":" << g->frame_rate << ",\n"
              << "  \"frame_count\":" << g->frame_count << ",\n"
              << "  \"parsed_frames_count\":" << g->frames.size() << ",\n"
              << "  \"initial_score\":" << g->initial_score << ",\n"
              << "  \"initial_lives\":" << g->initial_lives << ",\n"
              << "  \"counts\":{\"objects\":" << g->objects.size() << ",\"images\":" << g->images.size()
              << ",\"decoded_bank_pngs\":" << encoded_pngs.size() << ",\"orphan_images\":" << orphan_count
              << ",\"failed_images\":" << failed_images.size() << ",\"anim_frame_files\":" << anim_frame_files
              << ",\"counter_frame_files\":" << counter_frame_files << ",\"bundle_pngs\":" << bundle_png_ok
              << ",\"bundle_cgbi_uncrushed\":" << uncrushed_count << ",\"glsl_shaders\":" << pkg.shaders.size()
              << ",\"sounds\":" << g->sounds.size() << ",\"fonts\":" << g->fonts.size() << "},\n"
              << "  \"extensions\":[";
        for (size_t i = 0; i < g->extensions.size(); ++i) {
            if (i > 0) app_j << ',';
            app_j << "{\"handle\":" << g->extensions[i].handle << ",\"name\":" << json_esc(g->extensions[i].name) << "}";
        }
        app_j << "],\n  \"movement_extensions\":[";
        for (size_t i = 0; i < g->movement_extensions.size(); ++i) {
            if (i > 0) app_j << ',';
            app_j << json_esc(g->movement_extensions[i]);
        }
        app_j << "],\n  \"fonts\":[";
        for (size_t i = 0; i < g->fonts.size(); ++i) {
            if (i > 0) app_j << ',';
            app_j << "{\"handle\":" << g->fonts[i].handle << ",\"face\":" << json_esc(g->fonts[i].face)
                  << ",\"height\":" << g->fonts[i].height << ",\"weight\":" << g->fonts[i].weight
                  << ",\"italic\":" << (g->fonts[i].italic ? "true" : "false") << "}";
        }
        app_j << "],\n  \"frame_handles\":[";
        for (size_t i = 0; i < g->frame_handles.size(); ++i) {
            if (i > 0) app_j << ',';
            app_j << g->frame_handles[i];
        }
        app_j << "],\n  \"global_values\":[";
        for (size_t i = 0; i < g->global_values.size(); ++i) {
            if (i > 0) app_j << ',';
            app_j << g->global_values[i];
        }
        app_j << "],\n  \"global_strings\":[";
        for (size_t i = 0; i < g->global_strings.size(); ++i) {
            if (i > 0) app_j << ',';
            app_j << json_esc(g->global_strings[i]);
        }
        app_j << "]\n}\n";
        write_text(out_dir / "data/app_header.json", app_j.str());

        std::printf("pbdump complete -> %s\n", out_dir.c_str());
        std::printf("  objects: %zu | bank PNGs: %zu (orphans: %zu, failed: %zu) | anim frames: %zu | counter frames: %zu\n",
                    g->objects.size(), encoded_pngs.size(), orphan_count, failed_images.size(), anim_frame_files, counter_frame_files);
        std::printf("  bundle PNGs: %zu (CgBI uncrushed: %zu) | GLSL shaders: %zu | sounds: %zu | frames/layouts: %zu\n",
                    bundle_png_ok, uncrushed_count, pkg.shaders.size(), g->sounds.size(), g->frames.size());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "pbdump error: %s\n", e.what());
        return 1;
    }
}
