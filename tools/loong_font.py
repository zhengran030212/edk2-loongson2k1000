"""Build antialiased proportional CJK/Latin glyphs used in the LA setup UI.
No font files are loaded on the board. This is a coverage atlas, not a screenshot.
Noto Sans CJK under SIL OFL 1.1. See ModernSetupPkg/Assets/Fonts/LICENSE.NotoSansCJK.txt.
"""
from pathlib import Path
import re, sys, os
from PIL import ImageFont

def generate(out, regular, bold, index):
    words = (out / 'LoongsonUi.c').read_text() + (out / 'LoongsonGlue.c').read_text()
    ascii_set = ''.join(chr(i) for i in range(32,127)) + '°×·–…℃'
    labels = ''.join(re.findall(r'L"([^"\n]*)"',words))
    small = set(ascii_set + labels + '继续启动打开原生启动工具重启系统语言')
    extras = set()
    for cfile in sorted(out.glob('ModernSetup*.c')):
        extras.update(re.findall(r'[\u3000-\u9fff]',cfile.read_text()))
    for cfile in (out.parent.parent/'Library/ModernUiStringLib').glob('*.c'):
        extras.update(re.findall(r'[\u3000-\u9fff]',cfile.read_text()))
    # Live boot and HII titles can come from external UNI packages. Mirror
    # the staged glyph coverage, including the board-specific forms.
    upstream = out.parent.parent / 'Library/ModernUiRendererLib/ModernUiGlyphs.c'
    if upstream.exists():
        extras.update(chr(int(x,16)) for x in re.findall(
            r'^  \{ 0x([0-9A-Fa-f]+),',upstream.read_text(encoding='utf-8'),re.M))
    extras.update("龙芯超频设置启动维护管理器，。！？（）")
    rows = []
    data = bytearray()
    sizes = [(17,regular,small), (20,regular,small|extras), (23,bold,small|extras),
             (27,bold,small), (36,bold,small), (68,bold,set('龙芯教育派LAEducation Pi'))]
    for size,path,chars in sizes:
        font = ImageFont.truetype(str(path),size,index)
        for ch in sorted(chars):
            if not 32<=ord(ch)<65536:continue
            # One baseline per type size, including mixed Latin and Chinese.
            mask,offset = font.getmask2(ch, mode='L',anchor='ls')
            w,h = mask.size
            rows.append((size,ord(ch),w,h,offset[0],offset[1],round(font.getlength(ch)),len(data)))
            raw=bytes(mask)
            for i in range(0,len(raw),2):
                data.append((raw[i]&240) | (raw[i+1]>>4 if i+1<len(raw) else 0))
    with (out/'LoongsonGlyphs.generated.h').open('w') as f:
        f.write('/* Noto Sans CJK coverage atlas, SIL OFL 1.1 */\nstatic const LA_GLYPH mLaGlyphs[] = {\n')
        for a in rows: f.write('{'+','.join(map(str,a))+'},\n')
        f.write('};\nstatic const UINT8 mLaAlpha[] = {\n')
        for i in range(0,len(data),48):
            f.write(','.join(map(str,data[i:i+48]))+',\n')
        f.write('};\n')
    print('LA typography:',len(rows),'glyphs,',len(data),'bytes')
if __name__=='__main__':
    generate(Path(sys.argv[1]),sys.argv[2],sys.argv[3],int(sys.argv[4]))
