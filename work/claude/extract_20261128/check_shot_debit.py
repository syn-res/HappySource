"""Bounded original-x86 check of the MagicShot handler's AP decision (fragment 60A071..60A107 of the handler that
starts at 606850): after the skill id is chosen into [ebp-0xAC], the original bytes decide whether the shot is paid
and whether the projectile section (60A107..) runs or the handler exits (60B1C9).

Fragment run (EBP points at a fixture frame; no prologue executed). Stubs (only these):
  693710(actor)          does this caster use AP?  -> fixture value
  693950(actor, skill)   EffectiveCost (thiscall, ret 4, float in ST0) -> stub page `fld [v]; ret 4`
  693A80(actor, skill)   UseSkill (debit + report) -> recorded, ret 4
Stops: 60A107 (projectile section reached) and 60B1C9 (handler exit). Frame: [ebp-0xE8] actor, [ebp-0xAC] skill,
actor +0x4C AP. Output: output/check_shot_debit.json."""
import json, struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'extract_20261110'))
import nx
from unicorn import x86_const as ux

HERE = Path(__file__).resolve().parent
m, image = nx.machine()
STUB = 0x50000200
COST = 0x50000300
m.uc.mem_write(STUB, b'\xd9\x05' + struct.pack('<I', COST) + b'\xc2\x04\x00')   # fld dword [COST]; ret 4
STUB_RVA = STUB - image.base
actor = m.record
used = []


def run(skill, ap, cost, ap_user=1):
    frame = m.frame
    m.uc.mem_write(frame - 0x700, b'\0' * 0x800)
    m.uc.mem_write(actor, b'\0' * 0x200)
    m.put(frame - 0xE8, actor)
    m.put(frame - 0xAC, skill)
    m.f32(actor + 0x4C, ap)
    m.f32(COST, cost)
    used.clear()
    m.stubs = {0x693710: lambda x: x.ret(ap_user),
               0x693950: lambda x: x.uc.reg_write(ux.UC_X86_REG_EIP, STUB),
               0x693A80: lambda x: (used.append(x.arg(0)), x.ret(0, 4))[1]}
    m.run(0x60A071, fragment=True, allowed=[(0x60A071, 0x60A107), (STUB_RVA, STUB_RVA + 0x10)],
          stops=(0x60A107, 0x60B1C9))
    return m.ended


cases = []
for name, skill, ap, cost, user, want_end, want_used in [
    ('fire ball (12) with enough AP: paid, projectile', 12, 10.0, 7.0, 1, 0x60A107, [12]),
    ('weak fire ball shares skill 12: short of AP -> handler exits, no projectile', 12, 5.0, 7.0, 1, 0x60B1C9, []),
    ('exactly enough AP pays (cost > AP is the refusal)', 12, 7.0, 7.0, 1, 0x60A107, [12]),
    ('wind blast (14) paid', 14, 20.0, 13.0, 1, 0x60A107, [14]),
    ('strong fire ball (16) short -> exit', 16, 50.0, 55.0, 1, 0x60B1C9, []),
    ('lightning bolt (13) never checked or paid here', 13, 0.0, 15.0, 1, 0x60A107, []),
    ('lightning arrows (29) never checked or paid here', 29, 0.0, 99.0, 1, 0x60A107, []),
    ('caster without AP (693710 false): no check, no debit', 12, 0.0, 7.0, 0, 0x60A107, []),
    ('skill 0 (no shot skill): cost 0 paid', 0, 0.0, 0.0, 1, 0x60A107, [0]),
]:
    end = run(skill, ap, cost, user)
    assert end == want_end and used == want_used, (name, hex(end) if isinstance(end, int) else end, used)
    cases.append(dict(name=name, skill=skill, ap=ap, cost=cost, ap_user=user,
                      ended=f'{end:08X}', use_skill_calls=list(used)))
    print('PASS', name)
out = HERE / 'output' / 'check_shot_debit.json'
out.write_text(json.dumps({'image_sha256': image.sha256, 'fragment': '0060A071..0060A107', 'cases': cases,
                           'passed': len(cases)}, indent=1) + '\n', 'utf-8')
print(len(cases), 'cases ->', out)
