# Joins c*.mp4 with transitions, adds music, voice-over (v<k>_<j>.wav) and burned-in subtitles.
import json, subprocess, sys
d, tts, out, music_py = sys.argv[1:5]
spec = json.load(open(f'{d}/spec.json')); voice = json.load(open(f'{d}/voice.json'))
n = len(spec); T = 0.45
dur = lambda f: float(subprocess.check_output(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', f]))
D = [dur(f'{d}/c{i}.mp4') for i in range(n)]
st = [0.0]
for x in D[:-1]: st.append(st[-1] + x - T)
total = st[-1] + D[-1]
# schedule voice lines
lines = []; prev = 0
for k in range(n):
    for j, text in enumerate(voice.get(str(k), [])):
        f = f'{tts}/v{k}_{j}.wav'; ln = dur(f)
        s = max(st[k] + 0.35 + (7.5 if j else 0), prev + 0.3); prev = s + ln
        lines.append((s, ln, text, f, k))
def ts(t): h = int(t // 3600); m = int(t % 3600 // 60); s = t % 60; return f'{h}:{m:02d}:{s:05.2f}'
ass = ["[Script Info]", "ScriptType: v4.00+", "PlayResX: 1920", "PlayResY: 1080", "",
       "[V4+ Styles]", "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding",
       "Style: Sub,WenQuanYi Zen Hei,50,&H00FFFFFF,&H00FFFFFF,&H64100A06,&H64100A06,0,0,0,0,100,100,1,0,3,14,0,2,80,80,150,1", "",
       "[Events]", "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text"]
for s, ln, text, f, k in lines:
    pos = r'{\pos(960,880)}' if k == n - 1 else ''
    ass.append(f"Dialogue: 0,{ts(s)},{ts(s + ln + 0.35)},Sub,,0,0,0,,{{\\fad(150,150)}}{pos}{text}")
open(f'{d}/subs.ass', 'w', encoding='utf8').write('\n'.join(ass) + '\n')
subprocess.run(['python3', music_py, f'{d}/music.wav', f'{total:.3f}'], check=True)
trans = ['smoothleft'] * (n - 2) + ['fade']
fc = []; prev_l = '[0:v]'; acc = D[0]
for i in range(1, n):
    lab = f'[x{i}]' if i < n - 1 else '[vx]'
    fc.append(f'{prev_l}[{i}:v]xfade=transition={trans[i-1]}:duration={T}:offset={acc - T:.3f}{lab}')
    prev_l = lab; acc += D[i] - T
fc.append(f"[vx]ass={d}/subs.ass,fade=t=out:st={total-0.8:.3f}:d=0.8[v]")
cmd = ['ffmpeg', '-loglevel', 'error', '-y']
for i in range(n): cmd += ['-i', f'{d}/c{i}.mp4']
cmd += ['-i', f'{d}/music.wav']
for s, ln, text, f, k in lines: cmd += ['-i', f]
mi = n; vi = n + 1
aparts = [f'[{mi}:a]volume=0.30[m]']
for idx, (s, ln, text, f, k) in enumerate(lines):
    ms = int(s * 1000)
    aparts.append(f'[{vi+idx}:a]aresample=44100,aformat=channel_layouts=stereo,adelay={ms}|{ms},volume=1.6[a{idx}]')
aparts.append('[m]' + ''.join(f'[a{i}]' for i in range(len(lines))) + f'amix=inputs={len(lines)+1}:duration=first:normalize=0,alimiter=limit=0.95[aout]')
fc += aparts
cmd += ['-filter_complex', ';'.join(fc), '-map', '[v]', '-map', '[aout]', '-c:v', 'libx264', '-preset', 'slow', '-crf', '22',
        '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', '192k', '-movflags', '+faststart', '-t', f'{total:.3f}', out]
subprocess.run(cmd, check=True)
print('total', round(total, 2), 'lines', len(lines))
