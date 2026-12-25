#!/usr/bin/env python3
"""Executive Order's knife scene (src/clientscript/cscr_campaign_scenes.h).

The guard the player must knife walked off as the scene began. Applies the real
script adjustment to a fixture (and to the shipped script with --script), and
plays the scene in a model of the script VM's ordering: he is let go before the
change when the player is already in place, and held in every case after it.
"""
import argparse, itertools, os, re, subprocess, tempfile
from pathlib import Path

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--compiler', default='C:/msys64/ucrt64/bin/g++.exe')
p.add_argument('--script', type=Path, help='extracted maps/flashpoint_e2.gsc')
a = p.parse_args()
root = Path(__file__).resolve().parents[3]

# Model of the knife scene with the VM's rules: a notify queues its waiters oldest first
# (VM_Notify), the queue runs newest first (VM_Resume), threads run at once when started,
# and animation ends are delivered entity by entity, each followed by a full script run.
def scene(slots, ready_ms, fixed):
    waiters=[]; queue=[]; timers=[]; flags=set(); now=0; guard={'g1':[], 'g2':[]}; hold={}
    class T:
        def __init__(s,gen,ends=()): s.g=gen; s.ends=set(ends); s.dead=False
    def step(t):
        if t.dead: return
        try: op,arg=next(t.g)
        except StopIteration: t.dead=True; return
        if op=='waittill': waiters.append((arg,t))
        else: timers.append((now+arg,t))
    def start(gen,ends=()):
        t=T(gen,ends); allT.append(t); step(t)
    def notify(name):
        for t in allT:
            if name in t.ends: t.dead=True; waiters[:]=[w for w in waiters if w[1] is not t]; queue[:]=[q for q in queue if q is not t]
        for w in [w for w in waiters if w[0]==name]: waiters.remove(w); queue.append(w[1])
    def pump():
        while queue: step(queue.pop())
    def flag_set(f): flags.add(f); notify(f)
    def play(who,scene,length,loop=False): hold[who]=(scene,None if loop else now+length); guard[who].append((now,scene))
    def single(who,scene,length):     # anim_single_aligned: passes on the end, step by step
        play(who,scene,length)
        yield 'waittill',who+':end'
        notify('node:'+scene)
    def g1():
        start(single('g1','intro1',18100)); yield 'waittill','node:intro1'
        play('g1','wait1',0,True)
        if fixed: yield 'wait',50
        flag_set('READY')
        while 'GO' not in flags: yield 'waittill','GO'
        start(single('g1','attack1',13500)); yield 'waittill','node:attack1'
    def g2():
        start(single('g2','intro2',18100)); yield 'waittill','node:intro2'
        play('g2','wait2',0,True)
        while 'GO' not in flags: yield 'waittill','GO'
        start(single('g2','attack2',13500)); yield 'waittill','node:attack2'
    def trigger():
        while 'READY' not in flags: yield 'waittill','READY'
        flag_set('GO')
    def woods():
        yield 'wait',50                # Woods' goal
        while 'GO' not in flags: yield 'waittill','GO'
        notify('_contextual_melee_thread')
    def player():
        yield 'wait',ready_ms
        start(trigger()); start(woods())
    allT=[]
    start(g1()); start(g2(),['_contextual_melee_thread']); start(player()); pump()
    for now in range(50,26000,50):
        for who in slots:
            h=hold.get(who)
            if h and h[1]==now: hold[who]=None; notify(who+':end'); pump()
        due=[t for tm,t in timers if tm<=now]; timers[:]=[x for x in timers if x[0]>now]
        queue.extend(due); pump()
        if hold['g2'] is None: return f'guard 2 LET GO at {now/1000:.2f}s'
    return 'held: '+', '.join(s for _,s in guard['g2'])

READY = 'flag_set( "KARAMBIT_GUARDS_READY" );'
fixtures = [b'\tanim_node thread anim_loop_aligned( self, "karambit_wait_guard1" );\r\n\t' + READY.encode() + b'\r\n']
if a.script:
    fixtures.append(a.script.read_bytes())
program = r'''
#include <clientscript/cscr_campaign_scenes.h>
#include <fstream>
#include <iterator>
int main(int, char **argv) {
    std::ifstream in(argv[1], std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), {}), other = s;
    if (Scr_PatchCampaignSceneSource("maps/flashpoint_e3.gsc", other) || other != s) return 2;
    if (!Scr_PatchCampaignSceneSource("maps/flashpoint_e2.gsc", s)) return 3;
    other = s;
    if (Scr_PatchCampaignSceneSource("maps/flashpoint_e2.gsc", other) || other != s) return 4;
    std::ofstream(argv[2], std::ios::binary).write(s.data(), s.size());
}
'''
with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    env = dict(os.environ, PATH=str(Path(a.compiler).parent) + os.pathsep + os.environ['PATH'])
    (folder / 't.cpp').write_text(program)
    subprocess.run([a.compiler, '-std=c++20', '-I' + str(root / 'src'), str(folder / 't.cpp'), '-o', str(folder / 't.exe')], check=True, env=env)
    for text in fixtures:
        (folder / 'in').write_bytes(text)
        subprocess.run([str(folder / 't.exe'), str(folder / 'in'), str(folder / 'out')], check=True, env=env)
        done = (folder / 'out').read_bytes()
        inserted = re.search(rb'wait\( 0\.05 \); /\*[^*]*\*/ (?=' + re.escape(READY.encode()) + rb')', done)
        assert inserted and done.replace(inserted.group(), b'', 1) == text, 'more than the wait changed'
print(f'PASS: only the one-tick wait is added, once, in this script alone ({len(fixtures)} inputs)')

let_go = held = 0
for slots, ready in itertools.product((('g1', 'g2'), ('g2', 'g1')), range(1000, 22000, 500)):
    before, after = scene(slots, ready, False), scene(slots, ready, True)
    let_go += 'LET GO' in before
    assert ('LET GO' in before) == (slots[0] == 'g1' and ready <= 18000), (slots, ready, before)
    assert after == 'held: intro2, wait2, attack2', (slots, ready, after)
    held += 1
print(f'PASS: before, guard 2 is let go in {let_go} of {held} timings; after, held in all of them')
