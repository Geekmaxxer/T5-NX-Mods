#!/usr/bin/env python3
"""Camera direction repair (src/client_mp/cl_view_angles.h).

The report: after taking a launcher in the campaign the view only turned up and
down until the mission was restarted. Compiles the real helpers together with
the real pitch limiter from CL_CreateCmd and checks:
- without the repair, one bad frame leaves the yaw stuck and the pitch not;
- with it, both axes keep the last good direction and still turn;
- a yaw limiter like the pitch one would not do;
- normal and fast turning is untouched, and wrapping keeps the same command;
- a bad view kick clears, a normal one is left alone;
- the input code, the checkpoints and the kick code call the repair.
"""
import argparse, os, subprocess, tempfile
from pathlib import Path

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--compiler', default='C:/msys64/ucrt64/bin/g++.exe')
a = p.parse_args()
root = Path(__file__).resolve().parents[3]
def read(name): return (root / name).read_text(encoding='utf-8', errors='replace')

source = read('src/client_mp/cl_input_mp.cpp')
create = source[source.index('usercmd_s *__cdecl CL_CreateCmd(usercmd_s *result'):]
create = create[:create.index('\n}\n')]
order = ['CL_CheckViewAngles(LocalClientGlobals->viewangles, nullptr', 'CL_AdjustAngles(', 'CL_GamepadMove(', 'previousAngles, &', '<= 90.0 )', 'CL_WrapViewAngles(', 'CL_FinishMove(']
places = [create.index(text) for text in order]
assert places == sorted(places), 'repair is not around the input code'
checkpoint = read('src/game_mp/g_checkpoint_client_sp.cpp')
assert 'CL_CheckViewAngles(saved->viewangles' in checkpoint and 'CL_CheckViewAngles(cl.viewangles' in checkpoint
view = read('src/cgame_mp/cg_view_mp.cpp')
assert view.index('CL_RepairKick(') < view.index('CG_KickAngles(cgameGlob);')
print('PASS: input, checkpoints and view kick use the repair')

first = create.index('if ( (float)(LocalClientGlobals->viewangles[0] - oldAngles) <= 90.0 )')
limiter = create[first:create.index('oldAngles + 90.0;', first)] + 'oldAngles + 90.0;\n}\n'
program = r'''
#include <cstdio>
#include <cmath>
#include <initializer_list>
#include <limits>
#include "HEADER"
struct Client { float viewangles[3]; };
static void PitchLimiter(Client *LocalClientGlobals, float oldAngles) {
LIMITER
}
static int failed;
static void Check(bool ok, const char *what) { std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what); failed += !ok; }
static void Frame(Client &c, float pitch, float yaw, bool repair, const float *server) {
    if (repair) CL_RepairViewAngles(c.viewangles, server, server);
    const float before[3] = { c.viewangles[0], c.viewangles[1], c.viewangles[2] };
    c.viewangles[0] += pitch; c.viewangles[1] += yaw;
    if (repair) CL_RepairViewAngles(c.viewangles, before, server);
    PitchLimiter(&c, before[0]);
    if (repair) CL_WrapViewAngles(c.viewangles);
}
static unsigned short Packed(float angle) { return (unsigned short)(int)(angle * 182.04445f); }
int main() {
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    volatile float bads[] = { nan, inf, -inf, 3e8f };
    const float server[3] = { 1, 2, 0 };
    bool stuck = true, kept = true, turns = true, recovers = true, falls = true;
    for (float bad : bads) {
        Client old = {{ 10, 20, 0 }}, fixed = {{ 10, 20, 0 }};
        Frame(old, bad, bad, false, server); Frame(fixed, bad, bad, true, server);
        kept &= fixed.viewangles[0] == 10 && fixed.viewangles[1] == 20;
        const float oldPitch = old.viewangles[0], oldYaw = old.viewangles[1];
        for (int i = 0; i < 100; ++i) { Frame(old, 0.1f, 0.5f, false, server); Frame(fixed, 0.1f, 0.5f, true, server); }
        stuck &= !(old.viewangles[1] != oldYaw && std::isfinite(old.viewangles[1])) && std::isfinite(oldPitch) && old.viewangles[0] != oldPitch;
        turns &= std::fabs(fixed.viewangles[1] - 70) < 0.01f && std::fabs(fixed.viewangles[0] - 20) < 0.01f;
        // Already bad when the frame starts (an old checkpoint): the server's direction.
        Client late = {{ 10, bad, 0 }}; Frame(late, 0, 1, true, server);
        recovers &= late.viewangles[0] == 10 && late.viewangles[1] == 3;
        const float none[3] = { bad, bad, bad }; Client zero = {{ 10, bad, 0 }}; Frame(zero, 0, 1, true, none);
        falls &= zero.viewangles[1] == 1;
    }
    Check(stuck, "without the repair one bad frame stops left/right for good, not up/down (the report)");
    Check(kept, "with it the view stays where it was on the bad frame");
    Check(turns, "and both axes keep turning after it");
    Check(recovers, "a yaw that was already bad goes back to the server's direction");
    Check(falls, "or to zero when that is bad too");

    // What the pitch limiter does if it is given the yaw instead.
    Client jump = {{ 20, 0, 0 }}; jump.viewangles[0] += bads[0]; PitchLimiter(&jump, 20);
    Client bad = {{ nan, 0, 0 }}; PitchLimiter(&bad, bads[0]);
    Client flick = {{ 20 + 120, 0, 0 }}; PitchLimiter(&flick, 20);
    Check(jump.viewangles[0] == 110 && !std::isfinite(bad.viewangles[0]) && flick.viewangles[0] == 110,
          "the pitch limiter on yaw would jump 90 degrees, not fix a stored bad yaw, and cut a 120-degree flick to 90");

    Client a = {{ 0, 0, 0 }}, b = {{ 0, 0, 0 }}; int worst = 0;
    for (int i = 0; i < 5000; ++i) { float yaw = i % 7 == 0 ? 150.0f : 3.25f; a.viewangles[1] += yaw; Frame(b, 0, yaw, true, server);
        int d = (short)(Packed(a.viewangles[1]) - Packed(b.viewangles[1])); if ((d < 0 ? -d : d) > worst && a.viewangles[1] < 30000) worst = (d < 0 ? -d : d); }
    std::printf("      largest difference while wrapping: %d of 65536\n", worst);
    Check(worst <= 4 && std::fabs(b.viewangles[1]) <= 360, "fast turning is not limited, and wrapping sends the same direction");

    float angle = 4, speed = -300; bool normal = !CL_RepairKick(&angle, &speed) && angle == 4 && speed == -300;
    bool cleared = true;
    for (float value : { nan, inf, -inf }) {
        float k = value, v = 1; cleared &= CL_RepairKick(&k, &v) && k == 0 && v == 0;
        k = 1; v = value; cleared &= CL_RepairKick(&k, &v) && k == 0 && v == 0;
    }
    Check(normal && cleared, "a bad view kick clears, a normal one is left alone");
    return failed != 0;
}
'''.replace('HEADER', (root / 'src/client_mp/cl_view_angles.h').as_posix()).replace('LIMITER', limiter)
with tempfile.TemporaryDirectory() as folder:
    cpp, exe = Path(folder) / 't.cpp', Path(folder) / 't.exe'
    cpp.write_text(program, encoding='utf-8')
    env = dict(os.environ, PATH=str(Path(a.compiler).parent) + os.pathsep + os.environ['PATH'])
    subprocess.run([a.compiler, '-std=c++20', '-O2', '-Wall', '-Wextra', str(cpp), '-o', str(exe)], check=True, env=env)
    raise SystemExit(subprocess.run([str(exe)], env=env).returncode)
