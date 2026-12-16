import json, subprocess, sys, os
d = sys.argv[1]; rec = sys.argv[2]
spec = json.load(open(os.path.join(d, 'spec.json')))
for i, c in enumerate(spec):
    if 'anim' in c: continue
    dur = (c['to'] - c['ss']) / c['speed']
    card = c['kind'] == 'card'
    w = c.get('w', 900)
    base = f"[0:v]setpts=(PTS-STARTPTS)/{c['speed']},fps=30,crop=1849:1040:94:400,scale=1920:1080,setsar=1"
    if True:
        base += f",split[a][b];[b]crop={w}:240:0:0,boxblur=24:2[bl];[a][bl]overlay=0:0[v]"
    else:
        base += "[v]"
    fade = "fade=t=in:st=0.1:d=0.45:alpha=1" if card else "fade=t=in:st=0.5:d=0.6:alpha=1"
    fc = base + f";[1:v]format=rgba,{fade}[o];[v][o]overlay=0:0:shortest=1,format=yuv420p[out]"
    cmd = ['ffmpeg', '-loglevel', 'error', '-y', '-ss', str(c['ss']), '-t', str(c['to'] - c['ss']), '-i', f"{rec}/{c['src']}.mp4",
           '-loop', '1', '-t', f'{dur:.3f}', '-i', f'{d}/ov{i}.png', '-filter_complex', fc, '-map', '[out]', '-an',
           '-c:v', 'libx264', '-preset', 'fast', '-crf', '16', '-r', '30', f'{d}/c{i}.mp4']
    subprocess.run(cmd, check=True)
    print(i, round(dur, 2), flush=True)
