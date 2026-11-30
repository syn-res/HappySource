"""Portable recovered rules for Claude's adapter; no original code executes.

Scope: ordinary nine-skill patterns, supplied effective AP cost, well-formed log
tokens, and supplied zoom descriptor. Lifecycle/overrides are documented separately.
All arithmetic in the native pattern picker is single precision.
"""
import re
import struct

def f32(value):return struct.unpack('<f',struct.pack('<f',value))[0]

def pick_pattern(records,random_unit,campaign=False):
    """A57BA0: campaign filters campaign_=false only when its flag is true.

    `records` must retain the original native iteration order. JSON insertion
    order has not been proved identical to the native container's traversal.
    """
    eligible=[x for x in records if not campaign or x['campaign_']]
    total=0.0
    for record in eligible:total=f32(total+f32(record['rate_']))
    cumulative=0.0
    for record in eligible:
        cumulative=f32(cumulative+f32(f32(record['rate_'])/total))
        if cumulative>=f32(random_unit):return record
    return None

def next_skill(pattern,learned,category,disabled=False):
    """63D1C0: first unowned skill with a non-full A/B/T category."""
    if disabled:return None
    owned={s for row in learned for s in row}
    for skill in pattern:
        if skill not in category or skill in owned:continue
        row=category[skill]
        if len(learned[row])<3:return skill
    return None

def initial_skills(pattern,category,level=1,extra=0,granted=(),disabled=False):
    """692604..6926A7: grant storage precedes level+1+extra attempts.

    `granted` is already resolved equipment/mode data, not an equipment parser.
    The original separate all-skills override is outside this ordinary rule.
    """
    learned=[[],[],[]]
    for skill in granted:
        if skill in category and len(learned[category[skill]])<3:learned[category[skill]].append(skill)
    for _ in range(max(0,level+1+extra)):
        skill=next_skill(pattern,learned,category,disabled)
        if skill is not None:learned[category[skill]].append(skill)
    return learned

def readiness(duration,remaining):
    """63B4B0/63B570/63B630; intentionally no additional clamping."""
    # The original uses x87 division/subtraction before storing its float
    # return, not an SSE float store after each intermediate operation.
    return 1.0 if duration==0 else f32(1-f32(remaining)/f32(duration))

def cooldown_tick(remaining,dt):return max(0.0,f32(f32(remaining)-f32(dt)))

def ap_affordable(ap,effective_cost):return ap>=effective_cost

def hud_mask_scale(value):
    """Prior C02120 consumer: endpoint behavior is intentional, not 1-r."""
    return 100.0 if value<=0 or value>=1 else f32(f32(value)*100)

def log_name_color(token_team,viewer_team=None,is_self=False):
    if viewer_team is None:return 'ffffff'
    if is_self:return 'f0f020'
    return '2dc6ff' if token_team==viewer_team else 'ff5c5c'

def format_log_names(text,viewer_team=None,viewer_name=''):
    """716780 valid short [B:name]/[W:name] tokens only.

    This is not a full event generator, localizer or expiry policy. A production
    adapter must define safe handling for untrusted/malformed text separately.
    """
    def replace(match):
        team=0 if match[1]=='B' else 1
        # Native wcsncmp uses token length, so a prefix also matches.
        color=log_name_color(team,viewer_team,viewer_name.startswith(match[2]))
        return f"<font color='#{color}'>{match[2]}</font>"
    return re.sub(r'\[([BW]):([^\]]*)\]',replace,text)

def zoom_ratio(values,base_index,selected_index):
    return f32(f32(values[base_index])/f32(values[selected_index]))
