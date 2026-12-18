import numpy as np
out=np.load("data/floor_frf.npy",allow_pickle=True).item(); Tm=1e-4
def lp(f,fc): s=2j*np.pi*f; x=2*np.pi*fc*Tm; a=x/(x+1); return a/(1-(1-a)*np.exp(-s*Tm))
def nt(f,f0,zn,zd): s=2j*np.pi*f; w=2*np.pi*f0; return (s*s+2*zn*w*s+w*w)/(s*s+2*zd*w*s+w*w)
def C(f,kp,ki,fv,fo,n): s=2j*np.pi*f; c=(kp+ki*Tm/(1-np.exp(-s*Tm)))*lp(f,fv)*lp(f,fo); return c*(nt(f,*n) if n else 1)
now={"left":(4,200,200,200,None),"right":(4,200,400,400,None)}
cases={"now":None,"before (400/400)":(4,200,400,400,None)}
for f0 in (190,):
    for zn,zd in ((.05,.3),(.1,.5),(.1,.7),(.2,.7)):
        for fv,fo in ((400,400),(400,200)): cases["notch %d %.2f/%.1f, %d/%d"%(f0,zn,zd,fv,fo)]=(4,200,fv,fo,(f0,zn,zd))
for w in ("left","right"):
    for where in ("air","floor"):
        f1,h1,S1,c1,f2,h2,S2,c2=out[w,where]
        lo=(f2>=8)&(f2<=260)&(c2>.35); hi=(f1>260)&(f1<1200)&(c1>.35)
        f=np.r_[f2[lo],f1[hi]]; Sn=np.r_[S2[lo],S1[hi]]; h=np.r_[h2[lo],h1[hi]]; L=1/Sn-1
        print("=====",w,where,len(f),"frequencies")
        for n,q in cases.items():
            Ln=L if q is None else L*C(f,*q)/C(f,*now[w]); q=q or now[w]; Sx=1/(1+Ln); t=np.argmax(abs(Sx)); near=(f>170)&(f<215)
            st=lambda x: np.mean(abs((1+Ln)/h)[abs(f-x)<=3]); nz=abs(C(f,*q)*Sx)*2*np.pi*f
            print("  %-26s peak S %.1f at %3.0f Hz; below 100 Hz %.2f; S near 190 %.1f; stiffness 20/40 Hz %4.0f %5.0f; encoder noise gain at 190/260/490 Hz %4.0f %4.0f %4.0f"%(n,abs(Sx[t]),f[t],abs(Sx[f<100]).max(),abs(Sx[near]).max(),st(20),st(40),*(np.mean(nz[abs(f-x)<=12]) if (abs(f-x)<=12).any() else np.nan for x in (190,260,490))))
