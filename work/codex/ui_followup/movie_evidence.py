"""Compact exact movie evidence from independently exported originals."""
import json
from pathlib import Path
import re

HERE=Path(__file__).resolve().parent
SELECT={
 'UI_menu2/result':r'^(?:r[012]init|openScreen|refreshScreen|refreshScreenForResult|refreshScreenResult1|refreshScreenResult1_2|calcExpBarFrame|changeTab|changeScreenForResult|setRankBar|setRank|setHistory|setResultInfoObj|setResultInfoTotal|setResultInfoWarrior|setResultInfoCleric|setResultInfoMage|setQuest|clearQuest|setQuestSucsessNum|setQuestLabel)$',
 'UI_menu/campaign':r'^(?:setMissionSelectParam|refleshTutorialSelectScreen|setFocusTutorialButton|updateTutorialName|refreshScreen|setCampagnName|setSelectLevel|setupKeyHelpButton|setupMouseButton|selectBtn|setMenuName)$',
 'UI_Select/Select':r'(?!)',
}

def functions(text):
    lines=text.splitlines()
    for i,line in enumerate(lines):
        m=re.match(r'^function ([^(]+)\(',line)
        if not m:continue
        body=[line]
        for following in lines[i+1:]:
            if re.match(r'^ {5,}\d',following):body.append(following)
            else:break
        yield m.group(1), '\n'.join(body)

def main():
    report=[]
    for name,pattern in SELECT.items():
        graph=json.loads((HERE/'output/movies'/f'{name}.graph.json').read_text('utf-8'))
        rows=[]
        for node in graph['timelines']:
            for script in node['scripts']:
                for fn,body in functions(script['text']):
                    if re.fullmatch(pattern,fn):
                        rows.append(dict(name=fn,character=node['character'],frame=script['frame'],
                                         paths=[x for x in graph['paths'] if x['character']==node['character']],text=body))
        # Named root placements establish that result Total/Class/Scoreboard
        # clips ship in the movie; they are not missing native-drawn widgets.
        root=next(x for x in graph['timelines'] if x['character']==0)
        row=dict(movie=name,root_labels=root['labels'],root_placements=root['placements'],functions=rows)
        report.append(row)
        text=[]
        for f in rows:
            text.append(f"\n== Character {f['character']} frame {f['frame']} paths {[x['path'] for x in f['paths']]}\n{f['text']}")
        (HERE/'output'/(name.replace('/','_')+'_selected.as2.txt')).write_text('\n'.join(text)+'\n','utf-8')
        print(name,'functions',len(rows),'root',[(x['frame'],x['name'],x['character']) for x in root['placements'] if x['name'] in ('result1','result1_2','result2','bg','tutorial','core')])
        if 'result' in name:print('ROOT LABELS',root['labels'])
    (HERE/'output/movie_contract_evidence.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')

if __name__=='__main__':main()
