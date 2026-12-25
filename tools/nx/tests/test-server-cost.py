"""The server-cost changes give the original results: Huffman coding from
tables (msg_huffmanTables), the early-stop leaf walk (sv_linkLeafStop) and
the static model trace arrays and clip (cm_staticModelArrays,
cm_staticModelClip), each against the original code on random inputs."""
from pathlib import Path
import argparse
import re
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--compiler', default='/ucrt64/bin/g++.exe')
args = parser.parse_args()
root = Path(__file__).resolve().parents[3]
output = root / 'build-nx/server-cost-tests'
output.mkdir(parents=True, exist_ok=True)


def read(path):
    return (root / path).read_text().replace('\r\n', '\n')


def function(code, signature):
    start = code.index(signature)
    end = code.index('{', start) + 1
    depth = 1
    while depth:
        depth += (code[end] == '{') - (code[end] == '}')
        end += 1
    return code[start:end]


def block(code, first, last_signature):
    start = code.index(first)
    end = code.index(function(code, last_signature)) + len(function(code, last_signature))
    return code[start:end]


def struct(code, name):
    start = code.index('struct ' + name)
    return code[start:code.index('\n};', start) + 3]


no_includes = lambda text: re.sub(r'^#include .*$', '', text, flags=re.M).replace('#pragma once', '')

huffman_h = no_includes(read('src/qcommon/huffman.h'))
huffman_cpp = no_includes(read('src/qcommon/huffman.cpp'))
msg = read('src/qcommon/msg_mp.cpp')
hdata = msg[msg.index('const int msg_hData[256]'):]
hdata = hdata[:hdata.index('};') + 2]
tables = block(msg, 'huffman_t msgHuff;', 'int MSG_HuffmanCompressedSize(')
write = function(msg, 'int __cdecl MSG_WriteBitsCompress(')
read_bits = function(msg, 'unsigned int __cdecl MSG_ReadBitsCompress(')
init = function(msg, 'void MSG_initHuffmanInternal()')

cm_test = read('src/qcommon/cm_test.cpp')
leafs = '\n'.join(function(cm_test, s) for s in (
    'void __cdecl CM_BoxLeafnums_r(', 'void __cdecl CM_StoreLeafs(', 'int __cdecl CM_BoxLeafnums(',
    'static bool CM_BoxLeafnumsFirst_r(', 'int CM_BoxLeafnumsFirst(', 'static int CM_BoxLastLeaf_r(',
    'int CM_BoxLastLeaf('))
leaf_list = struct(read('src/qcommon/cm_trace.h'), 'leafList_s')

cm_world = read('src/qcommon/cm_world.cpp')
arrays = block(cm_world, 'const dvar_t *cm_staticModelArrays;', 'static inline bool CM_UseStaticModelArrays()')
static_traces = '\n'.join(function(cm_world, s) for s in (
    'void __cdecl CM_PointTraceStaticModels(', 'void __cdecl CM_PointTraceStaticModels_r(',
    'int __cdecl CM_PointTraceStaticModelsComplete(', 'int __cdecl CM_PointTraceStaticModelsComplete_r('))
tracebox = read('src/qcommon/cm_tracebox.cpp')
extents = function(tracebox, 'void __cdecl CM_CalcTraceExtents(') + '\n' + function(
    tracebox, 'int __cdecl intersect_extents_aabb(const TraceExtents *extents, const float *mins, const float *maxs, float fraction)')

source = output / 'server-cost.cpp'
source.write_text(r'''
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <algorithm>
#include <vector>
#ifndef __cdecl
#define __cdecl
#endif
#define __int8 char
#define __int16 short
#define _BYTE uint8_t
#define _WORD uint16_t
#define _DWORD uint32_t
#define _QWORD uint64_t
#define uint64 uint64_t
#define uint32 uint32_t
#define LOW_IND(x, part_type) 0
#define HIGH_IND(x, part_type) (sizeof(x) / sizeof(part_type) - 1)
#define DWORDn(x, n) (*((_DWORD *)&(x) + n))
#define LODWORD(x) DWORDn(x, LOW_IND(x, _DWORD))
#define HIDWORD(x) DWORDn(x, HIGH_IND(x, _DWORD))
#define __PAIR64__(high, low) (((uint64)(high) << 32) | (uint32)(low))
#define __debugbreak() assert(false)
#define iassert(x) assert(x)
#define nanassertvec3(x)
#define PROF_SCOPED(x)
template<class... T> bool Assert_MyHandler(T...) { assert(false); return false; }
template<class... T> void Com_Printf(T...) {}
template<class... T> const char *va(T...) { return ""; }
static unsigned int Sys_Milliseconds() { return 0; }
static void Com_Memset(unsigned int *d, int v, int n) { memset(d, v, n); }
struct dvar_s { struct { bool enabled; } current; };
typedef dvar_s dvar_t;
enum compressionType_t : unsigned char { COMPRESSION_TYPE_NONE = 0, COMPRESSION_TYPE_HUFFMAN = 1, COMPRESSION_TYPE_ZLIB = 2 };
static dvar_s off{}, tablesOn{{true}};
static const dvar_t *msg_zlibCompress = &off, *msg_zlibCompressOutput = &off, *msg_huffmanTables = &tablesOn;
static int inuse;
static int MSG_CompressWithZLib(unsigned __int8 *, int, unsigned __int8 *, int) { return 0; }
static unsigned int MSG_DecompressWithZLib(unsigned __int8 *, unsigned int, unsigned __int8 *, unsigned int) { return 0; }
''' + huffman_h + huffman_cpp + hdata + tables + write + read_bits + init + r'''

// The original coding: the walk up the tree a bit at a time, through the
// thread-local bit position.
static void OriginalTransmit(huff_t *huff, int ch, unsigned __int8 *fout, int *offset)
{
    bloc = *offset;
    huffman_send(huff->loc[ch], 0, fout);
    *offset = bloc;
}

static void TestHuffman(std::mt19937 &rng)
{
    MSG_initHuffmanInternal();
    assert(msgHuffTables);
    int messages = 0;
    for (int round = 0; round < 3000; ++round)
    {
        const int size = round < 20 ? round : (int)(rng() % 4000);
        std::vector<unsigned __int8> from(size);
        const int kind = round % 3;
        for (auto &b : from)
            b = kind == 0 ? (unsigned __int8)rng() : kind == 1 ? (rng() % 4 ? 0 : (unsigned __int8)rng())
                                                             : (unsigned __int8)(rng() % 16);
        // the original bytes and size, garbage after them as in a reused buffer
        // (a code may be longer than 8 bits: room for the coded bits before the fallback)
        const int room = 4 * size + 64;
        std::vector<unsigned __int8> reference(room, 0xCD), coded(room, 0xCD), walked(room, 0xCD);
        reference[0] = COMPRESSION_TYPE_HUFFMAN;
        int bit = 0;
        for (int i = 0; i < size; ++i)
            OriginalTransmit(&msgHuff.compressDecompress, from[i], reference.data() + 1, &bit);
        int referenceSize = ((bit + 7) >> 3) + 1;
        if (referenceSize > size + 1)
        {
            reference[0] = COMPRESSION_TYPE_NONE;
            memcpy(reference.data() + 1, from.data(), size);
            referenceSize = size + 1;
        }
        tablesOn.current.enabled = true;
        const int codedSize = MSG_WriteBitsCompress(false, from.data(), size, coded.data(), room);
        assert(codedSize == referenceSize && !memcmp(coded.data(), reference.data(), referenceSize));
        assert(MSG_HuffmanCompressedSize(from.data(), size) == referenceSize);
        tablesOn.current.enabled = false;
        const int walkedSize = MSG_WriteBitsCompress(false, from.data(), size, walked.data(), room);
        assert(walkedSize == referenceSize && !memcmp(walked.data(), reference.data(), referenceSize));
        assert(MSG_HuffmanCompressedSize(from.data(), size) == -1);

        // decoding: this message, and random bits read as one
        for (int pass = 0; pass < 2; ++pass)
        {
            std::vector<unsigned __int8> in(reference.begin(), reference.begin() + referenceSize);
            if (pass)
                for (size_t i = 1; i < in.size(); ++i)
                    in[i] = (unsigned __int8)rng();
            in[0] = COMPRESSION_TYPE_HUFFMAN;
            const int inSize = (int)in.size();
            in.resize(in.size() + 64, 0);
            std::vector<unsigned __int8> a(8 * inSize + 64, 0xAB), b(8 * inSize + 64, 0xAB);
            tablesOn.current.enabled = true;
            const unsigned int na = MSG_ReadBitsCompress(in.data(), inSize, a.data(), (unsigned)a.size());
            tablesOn.current.enabled = false;
            const unsigned int nb = MSG_ReadBitsCompress(in.data(), inSize, b.data(), (unsigned)b.size());
            assert(na == nb && !memcmp(a.data(), b.data(), na));
            if (!pass && reference[0] == COMPRESSION_TYPE_HUFFMAN)
                assert(na >= (unsigned)size && !memcmp(a.data(), from.data(), size));
        }
        ++messages;
    }
    tablesOn.current.enabled = true;
    printf("huffman: %d messages coded and decoded the same\n", messages);
}

// ---- the leaf walk: a random BSP with axial planes
struct cplane_s { float dist; int type; };
struct cLeaf_s { int cluster; };
struct cNode_t { cplane_s *plane; __int16 children[2]; };
''' + leaf_list + r'''
struct { std::vector<cNode_t> nodesv; std::vector<cLeaf_s> leafsv; std::vector<cplane_s> planes; cNode_t *nodes; cLeaf_s *leafs; } cm;
static int BoxOnPlaneSide(const float *mins, const float *maxs, const cplane_s *plane)
{
    if (mins[plane->type] >= plane->dist)
        return 1;
    if (maxs[plane->type] < plane->dist)
        return 2;
    return 3;
}
void __cdecl CM_StoreLeafs(leafList_s *ll, int nodenum);
''' + leafs + r'''
static int BuildBsp(std::mt19937 &rng, int depth, float lo[3], float hi[3])
{
    if (depth == 0 || rng() % 9 == 0)
    {
        cm.leafsv.push_back({rng() % 3 ? (int)(rng() % 400) : -1});
        return -1 - (int)(cm.leafsv.size() - 1);
    }
    const int axis = rng() % 3;
    const float dist = lo[axis] + (hi[axis] - lo[axis]) * (0.2f + 0.6f * (rng() % 1000) / 1000.0f);
    cm.planes.push_back({dist, axis});
    const int index = (int)cm.nodesv.size();
    cm.nodesv.push_back({});
    float mid[3];
    memcpy(mid, lo, sizeof(mid));
    mid[axis] = dist;
    float midHi[3];
    memcpy(midHi, hi, sizeof(midHi));
    midHi[axis] = dist;
    const int front = BuildBsp(rng, depth - 1, mid, hi);
    const int back = BuildBsp(rng, depth - 1, lo, midHi);
    cm.nodesv[index].children[0] = (__int16)front;
    cm.nodesv[index].children[1] = (__int16)back;
    cm.nodesv[index].plane = (cplane_s *)(intptr_t)(cm.planes.size() - 1);
    return index;
}

static void TestLeafs(std::mt19937 &rng)
{
    int queries = 0, stopped = 0;
    for (int map = 0; map < 40; ++map)
    {
        cm.nodesv.clear();
        cm.leafsv.clear();
        cm.planes.clear();
        cm.planes.reserve(1 << 14);
        float lo[3] = {-4096, -4096, -4096}, hi[3] = {4096, 4096, 4096};
        BuildBsp(rng, 13, lo, hi);
        if (cm.nodesv.empty())
            continue;
        for (auto &node : cm.nodesv)
            node.plane = &cm.planes[(intptr_t)node.plane];
        cm.nodes = cm.nodesv.data();
        cm.leafs = cm.leafsv.data();
        for (int q = 0; q < 3000; ++q)
        {
            float mins[3], maxs[3];
            const float size = (float)(rng() % 5 == 0 ? rng() % 8000 : rng() % 600);
            for (int i = 0; i < 3; ++i)
            {
                mins[i] = -4500.0f + (float)(rng() % 9000);
                maxs[i] = mins[i] + size * (rng() % 1000) / 1000.0f;
            }
            const int listSize = q % 4 == 0 ? (int)(rng() % 20) + 1 : 128;
            unsigned __int16 a[130], b[130];
            int lastLeaf = -7;
            const int na = CM_BoxLeafnums(mins, maxs, a, listSize, &lastLeaf);
            const int nb = CM_BoxLeafnumsFirst(mins, maxs, b, listSize);
            assert(na == nb && !memcmp(a, b, na * sizeof(a[0])));
            assert(CM_BoxLastLeaf(mins, maxs) == lastLeaf);
            stopped += na == listSize;
            ++queries;
        }
    }
    printf("leafs: %d boxes (%d with a full list) gave the same leaves and last leaf\n", queries, stopped);
}

// ---- static model traces: a world sector tree with models linked as
// CM_LinkStaticModel does, traced with the arrays and clip off and on
struct XModel { int contents; };
static int XModelGetContents(const XModel *model) { return model->contents; }
struct cStaticModelWritable { unsigned __int16 nextModelInWorldSector; };
struct cStaticModel_s { cStaticModelWritable writable; XModel *xmodel; float absmin[3], absmax[3]; int solid; };
struct worldSector_s
{
    struct { int contentsStaticModels; unsigned __int16 staticModels; } contents;
    struct { float dist; unsigned __int16 axis; unsigned __int16 child[2]; } tree;
};
struct { worldSector_s sectors[1024]; } cm_world;
struct { cStaticModel_s *staticModelList; unsigned int numStaticModels; } cmsm;
#define cm cmsm
union hv { float v[4]; unsigned int u[4]; };
struct hybrid_vector { hv vec; };
struct TraceExtents { hybrid_vector start, end, invDelta; };
struct locTraceWork_t { int contents; TraceExtents extents; float clipScale; float clipMargin; };
struct staticmodeltrace_t { TraceExtents extents; int contents; };
struct trace_t { float fraction; int hitId; };
''' + extents + r'''
// a model's own geometry: its box, entered on the segment before the hit (some
// models are not solid where their box is)
static bool SegmentBox(const cStaticModel_s *m, const float *start, const float *end, float &enter)
{
    float t0 = 0.0f, t1 = 1.0f;
    for (int i = 0; i < 3; ++i)
    {
        const float d = end[i] - start[i];
        if (d == 0.0f)
        {
            if (start[i] < m->absmin[i] || start[i] > m->absmax[i])
                return false;
            continue;
        }
        float a = (m->absmin[i] - start[i]) / d, b = (m->absmax[i] - start[i]) / d;
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1)
            return false;
    }
    enter = t0;
    return m->solid;
}
static void CM_TraceStaticModel(cStaticModel_s *m, trace_t *trace, const float *start, const float *end, int)
{
    float enter;
    if (SegmentBox(m, start, end, enter) && enter < trace->fraction)
    {
        trace->fraction = enter;
        trace->hitId = (int)(m - cmsm.staticModelList);
    }
}
static int CM_TraceStaticModelComplete(cStaticModel_s *m, const float *start, const float *end, int)
{
    float enter;
    return !SegmentBox(m, start, end, enter);
}
void __cdecl CM_PointTraceStaticModels_r(locTraceWork_t *tw, unsigned __int16 nodeIndex, const float *p1_, const float *p2, trace_t *trace);
int __cdecl CM_PointTraceStaticModelsComplete_r(const staticmodeltrace_t *clip, unsigned __int16 nodeIndex, const float *p1_, const float *p2);
''' + arrays + static_traces + r'''
#undef cm
static int sectorCount;
static unsigned __int16 BuildSectors(int depth, float lo[2], float hi[2])
{
    const unsigned __int16 index = (unsigned __int16)sectorCount++;
    worldSector_s &s = cm_world.sectors[index];
    s = {};
    if (depth == 0)
        return index;
    const int axis = depth & 1;
    s.tree.axis = (unsigned __int16)axis;
    s.tree.dist = (lo[axis] + hi[axis]) * 0.5f;
    float mid[2] = {lo[0], lo[1]}, midHi[2] = {hi[0], hi[1]};
    mid[axis] = s.tree.dist;
    midHi[axis] = s.tree.dist;
    s.tree.child[0] = BuildSectors(depth - 1, mid, hi);
    s.tree.child[1] = BuildSectors(depth - 1, lo, midHi);
    return index;
}

// CM_LinkStaticModel's placement: child 0 strictly above the split, child 1
// strictly below, else this sector
static void LinkModel(unsigned int modelnum)
{
    cStaticModel_s *m = &cmsm.staticModelList[modelnum];
    unsigned __int16 index = 1;
    for (;;)
    {
        worldSector_s &s = cm_world.sectors[index];
        s.contents.contentsStaticModels |= m->xmodel->contents;
        if (!s.tree.child[0])
            break;
        if (m->absmin[s.tree.axis] > s.tree.dist)
            index = s.tree.child[0];
        else if (m->absmax[s.tree.axis] < s.tree.dist)
            index = s.tree.child[1];
        else
            break;
    }
    m->writable.nextModelInWorldSector = cm_world.sectors[index].contents.staticModels;
    cm_world.sectors[index].contents.staticModels = (unsigned __int16)(modelnum + 1);
}

static void TestStaticModels(std::mt19937 &rng)
{
    static dvar_s arraysOn{{true}}, clipOn{{true}};
    cm_staticModelArrays = &arraysOn;
    cm_staticModelClip = &clipOn;
    XModel kinds[3] = {{1}, {2}, {3}};
    int traces = 0, hits = 0;
    for (int map = 0; map < 20; ++map)
    {
        sectorCount = 1; // (sector 0 is unused, as in cm_world)
        float lo[2] = {-8192, -8192}, hi[2] = {8192, 8192};
        BuildSectors(8, lo, hi);
        std::vector<cStaticModel_s> models(2000);
        for (auto &m : models)
        {
            m = {};
            m.xmodel = &kinds[rng() % 3];
            m.solid = rng() % 4 != 0;
            for (int i = 0; i < 3; ++i)
            {
                m.absmin[i] = -8000.0f + (float)(rng() % 16000);
                m.absmax[i] = m.absmin[i] + 4.0f + (float)(rng() % (rng() % 10 ? 200 : 3000));
            }
        }
        cmsm.staticModelList = models.data();
        cmsm.numStaticModels = (unsigned int)models.size();
        for (unsigned int i = 0; i < models.size(); ++i)
            LinkModel(i);
        CM_BuildStaticModelArrays();
        for (int t = 0; t < 20000; ++t)
        {
            float start[3], end[3];
            for (int i = 0; i < 3; ++i)
            {
                start[i] = -8000.0f + (float)(rng() % 16000);
                end[i] = t % 3 ? -8000.0f + (float)(rng() % 16000) : start[i] + (float)(rng() % 64) - 32.0f;
            }
            const int mask = 1 + (int)(rng() % 3);
            const float first = t % 5 == 0 ? 1.0f : (float)(rng() % 1000 + 1) / 1000.0f;
            trace_t results[4];
            for (int mode = 0; mode < 4; ++mode)
            {
                arraysOn.current.enabled = mode & 1;
                clipOn.current.enabled = (mode & 2) != 0;
                results[mode] = {first, -1};
                CM_PointTraceStaticModels(&results[mode], start, end, mask);
            }
            for (int mode = 1; mode < 4; ++mode)
                assert(!memcmp(&results[mode], &results[0], sizeof(trace_t)));
            arraysOn.current.enabled = false;
            const int completeOff = CM_PointTraceStaticModelsComplete(start, end, mask);
            arraysOn.current.enabled = true;
            assert(CM_PointTraceStaticModelsComplete(start, end, mask) == completeOff);
            hits += results[0].hitId >= 0;
            ++traces;
        }
    }
    printf("static models: %d traces (%d hits) the same with the arrays and clip off and on\n", traces, hits);
}

int main()
{
    std::mt19937 rng(20261214);
    TestHuffman(rng);
    TestLeafs(rng);
    TestStaticModels(rng);
    puts("server cost: all the same");
}
''')
binary = output / 'server-cost.exe'
subprocess.run([args.compiler, '-std=c++20', '-O1', '-g', '-Wno-attributes', str(source), '-o', str(binary)], check=True)
subprocess.run([str(binary)], check=True)
