import numpy as np
from scipy import signal
from analyse_sysid import position, response

CPR=1<<24
def avg(d,names,dec,y,n=1024):
    fs=50000./dec; E=0
    for nm in names:
        e=d[nm+"/excitation"].astype(float); k=dict(fs=fs,nperseg=n,noverlap=n//2)
        i=d[nm+"/i_q"].astype(float); r=d[nm+"/i_q_desired"].astype(float); p=signal.detrend(position(d,nm,CPR))
        f,ee=signal.welch(e,**k); c=lambda v: signal.csd(e,v,**k)[1]; pv=lambda v: signal.welch(v,**k)[1]
        E=E+np.array([ee,c(i),c(r),c(p),pv(p),pv(r)])
    ee,ei,er,ep,pp,rr=E; return f[1:],(ep/ei)[1:],(er/ee)[1:],(abs(ep)**2/(ee*pp)).real[1:]
out={}
for w in ("left","right"):
    for where,file,fast,slow in (("air","data/%s.npz",["mech/fast0"],["mech/slow0"]),("floor","data/floor_%s.npz",["mech/fast_1_0","mech/fast_2_2","mech/fast_2_4"],["mech/slow_1_1","mech/slow_2_3"])):
        d=dict(np.load(file%w)); f,h,Sn,c=avg(d,fast,5,0,512); fs,hs,Ss,cs=avg(d,slow,50,0,1024); out[w,where]=(f,h,Sn,c,fs,hs,Ss,cs)
        a=abs(h)*(2*np.pi*f)**2; as_=abs(hs)*(2*np.pi*fs)**2
        print("#####",w,where); sel=[np.argmin(abs(fs-x)) for x in (2,4,6,8,10,15,20,30,40,60,80)]
        print(" slow: Hz accel/A |S| coh: "," ".join("%.0f:%.1f/%.2f(%.2f)"%(fs[t],as_[t],abs(Ss[t]),cs[t]) for t in sel))
        print(" fast: Hz accel/A phase |S| coh: "," ".join("%.0f:%.0f/%.0f/%.2f(%.2f)"%(f[t],a[t],np.degrees(np.angle(h[t])),abs(Sn[t]),c[t]) for t in range(2,34)))
        u=(c>.3)&(f<1500); t=np.argmax(abs(Sn)*u); us=cs>.5; ts=np.argmax(abs(Ss)*us); print(" peak |S| fast %.1f at %.0f Hz; slow %.1f at %.0f Hz"%(abs(Sn[t]),f[t],abs(Ss[ts]),fs[ts]))
    for where,file in (("air","data/%s.npz"),("floor","data/floor_%s.npz")):
        d=dict(np.load(file%w)); i=d["noise/slow0/i_q_desired"].astype(float); v=d["noise/slow0/v_q"].astype(float); f,P=signal.welch(i,5000,nperseg=1024); top=np.argsort(P)[::-1][:6]
        print(where,"hold still: iq desired %.4f A, vq %.3f V, peaks"%(np.std(i),np.std(v))," ".join("%.0f"%f[t] for t in top))
np.save("data/floor_frf.npy",np.array(out,dtype=object),allow_pickle=True)
