"""Compact views of evidence; no new native interpretations are made here."""
import argparse
import json
from pathlib import Path
import re
import recover

def main():
    p=argparse.ArgumentParser(__doc__)
    p.add_argument('--asm',nargs='*',default=[])
    p.add_argument('--range',default='0:0xffffffff')
    p.add_argument('--match',default='.')
    p.add_argument('--graph')
    p.add_argument('--function')
    p.add_argument('--list-functions',action='store_true')
    p.add_argument('--max-lines',type=int,default=180)
    args=p.parse_args();lo,hi=(int(x,0) for x in args.range.split(':'))
    printed=0
    for name in args.asm:
        doc=json.loads((recover.HERE/'output'/name).read_text('utf-8'))
        instructions={i['rva']:i for t in doc['traces'] for i in t['instructions']}
        print('EVIDENCE',name)
        for rva,i in sorted(instructions.items()):
            text=f"{rva:08x} {i['mnemonic']:8} {i['operands']} ; {i['annotation']}"
            if lo<=rva<hi and re.search(args.match,text):
                print(text);printed+=1
                if printed>=args.max_lines:print('VIEW LIMIT');return
    if args.graph:
        doc=json.loads((recover.HERE/'output/movies'/args.graph).read_text('utf-8'))
        for node in doc['timelines']:
            if args.list_functions:
                for script in node['scripts']:
                    for line in script['functions']:
                        if re.search(args.match,line):print(node['character'],script['frame'],line)
            elif args.function:
                for script in node['scripts']:
                    lines=script['text'].splitlines();active=False
                    for line in lines:
                        if line.startswith('function '):
                            active=bool(re.search(args.function,line))
                            if active:print(f"TIMELINE {node['character']} FRAME {script['frame']}")
                        elif active and line and not re.match(r'^ {5,}\d',line):active=False
                        if active:
                            print(line);printed+=1
                            if printed>=args.max_lines:print('VIEW LIMIT');return
            elif re.search(args.match,str(node)):
                print('TIMELINE',node['character'],'frames',node['frame_count'],'labels',node['labels'])
                print('placements',node['placements'])
                print('functions',[x for script in node['scripts'] for x in script['functions']])

if __name__=='__main__':main()
