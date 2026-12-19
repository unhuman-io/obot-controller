"""Phase resistance and the deadband's error from measure_dc.py's recordings. Peak volts of a phase."""
import numpy as np
from scipy import optimize
K="i_a i_b i_c i_d i_q v_d v_q vbus".split()
SH={"tanh":lambda x:np.tanh(x),"atan":lambda x:2/np.pi*np.arctan(np.pi/2*x),"x/(1+|x|)":lambda x:x/(1+abs(x)),"clip":lambda x:np.clip(x,-1,1),"x/sqrt(1+x2)":lambda x:x/np.sqrt(1+x*x)}
A=np.array([0,1,-1])*2*np.pi/3
def load(w):
    d=np.load("data/dc_%s.npz"%w); n=[k for k in d.files if "/" in k]; g=1 if "phase_volts" in d.files else 2/3.; return n,[d[k].astype(float) for k in n],g
if __name__=="__main__":
    for w in ("right","left"):
        n,raw,g=load(w); m=np.array([x.mean(0) for x in raw]); se=np.array([x[:,5].std()/np.sqrt(len(x)) for x in raw])
        i=m[:,3]; vd,vq,vb=g*m[:,5],g*m[:,6],m[:,7]
        # the angle of the d axis: phase currents against i_d
        big=abs(i)>2.5; ph=m[big][:,:3]/i[big][:,None]; best=min(np.linspace(0,2*np.pi,7201),key=lambda t:np.sum((ph-ph.mean(1)[:,None]-np.cos(t+A))**2)); c,s=np.cos(best+A),np.sin(best+A)
        print("=====",w,"d axis at %.1f deg, phases per A %s; noise of a mean %.2f mV; sum of currents %.3f"%(np.degrees(best),np.round(c,2),1e3*g*se.mean(),abs(m[:,:3].sum(1)).max()))
        ripple=[x[:,:3].std(0).mean() for x in raw]; print("  ripple of a phase's current %.3f A"%np.mean(ripple))
        for name,f in SH.items():
            def model(q,samples=False):
                R,V,I,od,oq=q
                if samples:  # the error of every sample's currents, then the mean
                    ed=[];eq=[]
                    for x,v in zip(raw,vb):
                        e=V*v/41*f(x[:,:3]/I); ed.append((2/3*(e*c).sum(1)).mean()); eq.append((2/3*(e*-s).sum(1)).mean())
                    ed,eq=np.array(ed),np.array(eq)
                else:
                    e=(V*vb/41)[:,None]*f(i[:,None]*c/I); ed=2/3*(e*c).sum(1); eq=2/3*(e*-s).sum(1)
                return R*i+ed+od, eq+oq
            def res(q): a,b=model(q); return np.r_[a-vd,(b-vq)*.5 ]*1e3
            r=optimize.least_squares(res,[.16,.25,.8,0,0],x_scale=[.1,.1,.5,.01,.01]); rq=optimize.least_squares(lambda q:np.r_[res(np.r_[q])[:len(i)]],r.x)
            J=r.jac; cov=np.linalg.inv(J.T@J)*(r.fun@r.fun)/(len(r.fun)-5)
            print("  %-13s R %.4f +- %.4f ohm  deadband %.4f V (%.0f ns) over %.3f A  offsets %.1f %.1f mV  rms d %.2f q %.2f mV  |d only: R %.4f V %.4f I %.3f rms %.2f"%(name,r.x[0],np.sqrt(cov[0,0]),r.x[1],r.x[1]/41*20e3,r.x[2],1e3*r.x[3],1e3*r.x[4],np.sqrt(np.mean(r.fun[:len(i)]**2)),2*np.sqrt(np.mean(r.fun[len(i):]**2)),*rq.x[:3],np.sqrt(np.mean(rq.fun[:len(i)]**2))))
        hi=i>=2.9; lo=i<=-2.9; print("  slope 3 to 5 A: %.4f and %.4f ohm"%(np.polyfit(i[hi],vd[hi],1)[0],np.polyfit(i[lo],vd[lo],1)[0]))
        for k,a in enumerate(n): print("    %-9s vd %.4f"%(a,vd[k]),end="" if k%5<4 else "\n")
