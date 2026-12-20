#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""RevAH: +30% beyond JLCPCB rated tolerance corner-robust tuning.
Changes vs RevAG:
- coil trace width 0.60 -> 0.50 mm on all 9 F.Cu coil gr_lines (cuts inner-copper eddy loss ~18%, L up ~2.2%)
- C16/C17 (NFC C0) 220pF -> 200pF
- C24/C25 (NFC series) 47pF -> 43pF
- C32/C33 remain 270pF; L2/L3 remain 560nH
- R25/R26 0.80R -> 0.806R (E96 1%); fixed, no resistor tuning
- trim bank unchanged 0..63.5pF; recommended default 30.5pF = 16+8+4+2+0.5 (C37/C38 32pF and C43/C49 1pF DNP)
"""
import re, uuid
SRC='OpenStu_v11_revAG_trim.kicad_pcb'; DST='OpenStu_v11_revAH_extreme30.kicad_pcb'
s=open(SRC,encoding='utf-8').read()
def blocks(txt,key):
    out=[]; i=0; pat=re.compile(r'\('+key+r'(?=[\s\)])')
    while True:
        m=pat.search(txt,i)
        if not m: break
        j=m.start(); d=0; k=j
        while k<len(txt):
            if txt[k]=='(': d+=1
            elif txt[k]==')':
                d-=1
                if d==0: break
            k+=1
        out.append((j,k+1)); i=k+1
    return out
# --- coil width 0.6 -> 0.5 ---
cnt=0
for a,b in reversed(blocks(s,'gr_line')):
    blk=s[a:b]
    lay=re.search(r'\(layer "?([^"\)]+)"?\)',blk); w=re.search(r'\(width ([0-9.]+)\)',blk)
    st=re.search(r'\(start ([0-9.\-]+) ([0-9.\-]+)\)',blk); en=re.search(r'\(end ([0-9.\-]+) ([0-9.\-]+)\)',blk)
    if lay and lay.group(1)=='F.Cu' and w and abs(float(w.group(1))-0.6)<1e-6 and st and en and not(float(st.group(1))<10 and float(en.group(1))<10):
        nb=blk[:w.start(1)]+'0.50'+blk[w.end(1):]
        s=s[:a]+nb+s[b:]; cnt+=1
assert cnt==9, cnt
# --- footprint values ---
def ref_of(fb):
    m=re.search(r'\(fp_text reference "([^"]+)"',fb); return m.group(1) if m else ''
def set_val(fb,newval):
    pat=re.compile(r'(\(fp_text value ")([^"]*)(")'); m=pat.search(fb); assert m, fb[:80]
    return fb[:m.start()]+m.group(1)+newval+m.group(3)+fb[m.end():]
updates={'C16':'200pF','C17':'200pF','C24':'43pF','C25':'43pF','C32':'270pF','C33':'270pF','R25':'0.806R','R26':'0.806R',
         'C37':'32pF','C38':'32pF','C39':'16pF','C45':'16pF','C40':'8pF','C46':'8pF','C41':'4pF','C47':'4pF',
         'C42':'2pF','C48':'2pF','C43':'1pF','C49':'1pF','C44':'0.5pF','C50':'0.5pF'}
seen=set()
for a,b in reversed(blocks(s,'footprint')):
    fb=s[a:b]; ref=ref_of(fb)
    if ref in updates:
        s=s[:a]+set_val(fb,updates[ref])+s[b:]; seen.add(ref)
assert seen==set(updates), set(updates)-seen
open(DST,'w',encoding='utf-8').write(s)
print('wrote',DST,'coil lines',cnt)
