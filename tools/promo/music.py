import numpy as np, wave, sys
SR=44100; DUR=float(sys.argv[2]); BPM=100; beat=60/BPM
n=int(SR*DUR); t=np.arange(n)/SR; out=np.zeros(n)
def note(m): return 440*2**((m-69)/12)
chords=[[57,60,64,67],[53,57,60,64],[48,52,55,59],[55,59,62,65]]  # Am7 Fmaj7 Cmaj7 G7
bar=4*beat
for i in range(int(DUR/bar)+1):
    s=int(i*bar*SR); e=min(n,int((i+1)*bar*SR)+SR//2)
    if s>=n: break
    tt=np.arange(e-s)/SR; env=np.minimum(1,tt/0.6)*np.exp(-tt*0.35)
    for m in chords[i%4]:
        f=note(m); out[s:e]+=0.06*env*(np.sin(2*np.pi*f*tt)+0.3*np.sin(2*np.pi*2*f*tt+0.3)+0.15*np.sin(2*np.pi*f*1.003*tt))
    # bass
    f=note(chords[i%4][0]-12)
    for k in range(4):
        bs=s+int(k*beat*SR); be=min(n,bs+int(beat*SR))
        if bs>=n: break
        tb=np.arange(be-bs)/SR; out[bs:be]+=0.10*np.exp(-tb*3)*np.sin(2*np.pi*f*tb)
    # arpeggio (eighths) after intro
    if i*bar>3:
        for k in range(8):
            m=chords[i%4][(k*3)%4]+12; asx=s+int(k*beat/2*SR); ae=min(n,asx+int(beat*SR))
            if asx>=n: break
            ta=np.arange(ae-asx)/SR; out[asx:ae]+=0.035*np.exp(-ta*6)*np.sin(2*np.pi*note(m)*ta)
# drums after 5.5s until 72s
rng=np.random.default_rng(1)
k=0
while k*beat<DUR:
    st=k*beat
    if 3.2<=st<DUR-4:
        s=int(st*SR); L=int(0.25*SR); tk=np.arange(min(L,n-s))/SR
        f=50+80*np.exp(-tk*30); out[s:s+len(tk)]+=0.32*np.exp(-tk*9)*np.sin(2*np.pi*np.cumsum(f)/SR)
        h=int((st+beat/2)*SR); L=int(0.05*SR)
        if h+L<n: out[h:h+L]+=0.05*rng.standard_normal(L)*np.exp(-np.arange(L)/SR*80)
    k+=1
fade=np.ones(n); fi=int(1.5*SR); fo=int(4*SR)
fade[:fi]=np.linspace(0,1,fi); fade[-fo:]=np.linspace(1,0,fo)
out*=fade; out/=np.abs(out).max()*1.15
x=(out*32767).astype(np.int16); st=np.stack([x,x],1)
w=wave.open(sys.argv[1],'wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(st.tobytes()); w.close()
