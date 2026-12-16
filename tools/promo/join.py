import json, subprocess, sys, os
d = sys.argv[1]; out = sys.argv[2]; music_py = sys.argv[3]
spec = json.load(open(f'{d}/spec.json'))
n = len(spec); T = 0.45
durs = [float(subprocess.check_output(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', f'{d}/c{i}.mp4'])) for i in range(n)]
trans = ['fadeblack'] + ['smoothleft'] * (n - 3) + ['fade']
fc = []; prev = '[0:v]'; acc = durs[0]
for i in range(1, n):
    off = acc - T
    lab = f'[x{i}]' if i < n - 1 else '[vx]'
    fc.append(f'{prev}[{i}:v]xfade=transition={trans[i-1]}:duration={T}:offset={off:.3f}{lab}')
    prev = lab; acc = acc + durs[i] - T
total = acc
fc.append(f'[vx]fade=t=out:st={total-0.8:.3f}:d=0.8[v]')
subprocess.run(['python3', music_py, f'{d}/music.wav', f'{total:.3f}'], check=True)
cmd = ['ffmpeg', '-loglevel', 'error', '-y']
for i in range(n): cmd += ['-i', f'{d}/c{i}.mp4']
cmd += ['-i', f'{d}/music.wav', '-filter_complex', ';'.join(fc), '-map', '[v]', '-map', f'{n}:a',
        '-c:v', 'libx264', '-preset', 'medium', '-crf', '19', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', '160k', '-shortest', '-movflags', '+faststart', out]
subprocess.run(cmd, check=True)
print('total', round(total, 2))
