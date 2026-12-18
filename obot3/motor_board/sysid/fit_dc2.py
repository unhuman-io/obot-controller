"""The same with the deadband's error as a table over the phase current, constant beyond its last knot"""
import numpy as np
from scipy import optimize
from fit_dc import load, A
def fit(ws, knots, fixR=None, verbose=True):
    D=[]
    for w in ws:
        n,raw=load(w); m=np.array([x.mean(0) for x in raw]); g=2/3.; i=m[:,3]; big=abs(i)>2.5; ph=m[big][:,:3]/i[big][:,None]
        t=min(np.linspace(0,2*np.pi,7201),key=lambda t:np.sum((ph-ph.mean(1)[:,None]-np.cos(t+A))**2)); D.append((i,g*m[:,5],g*m[:,6],m[:,7],np.cos(t+A),np.sin(t+A),w))
    k=np.r_[0,knots]
    def err(i,y): return np.sign(i)*np.interp(abs(i),k,np.r_[0,y])
    def res(q,split=False):
        out=[]
        for j,(i,vd,vq,vb,c,s,w) in enumerate(D):
            R=q[j] if fixR is None else fixR; y=q[len(D):len(D)+len(knots)]; e=err(i[:,None]*c,y)*(vb/41)[:,None]
            a=R*i+2/3*(e*c).sum(1)+q[-2*len(D)+2*j]-vd; b=-2/3*(e*s).sum(1)+q[-2*len(D)+2*j+1]-vq; out.append(np.r_[a,b*.3]*1e3)
        return out if split else np.concatenate(out)
    q0=np.r_[[.15]*len(D),np.linspace(.05,.25,len(knots)),np.zeros(2*len(D))]; r=optimize.least_squares(res,q0); J=r.jac; cov=np.linalg.pinv(J.T@J)*(r.fun@r.fun)/(len(r.fun)-len(q0)); sd=np.sqrt(np.diag(cov))
    rd=[np.sqrt(np.mean(x[:len(x)//2]**2)) for x in res(r.x,True)]; rqv=[np.sqrt(np.mean(x[len(x)//2:]**2))/.3 for x in res(r.x,True)]
    if verbose: print(ws,"knots to %.2f A: R"%knots[-1]," ".join("%.4f+-%.4f"%(a,b) for a,b in zip(r.x[:len(D)],sd)),"; error V"," ".join("%.2f:%.3f"%(a,b) for a,b in zip(knots,r.x[len(D):])),"; rms d",np.round(rd,2),"q",np.round(rqv,1),"mV")
    return r.x,rd
if __name__=="__main__":
    for last in (1.5,1.75,2.0,2.25,2.5,3,3.5):
        kn=[x for x in (.25,.5,.75,1,1.25,1.5,2,2.5,3) if x<last-.1]+[last]
        fit(("left","right"),np.array(kn))
    for w in ("left","right"): fit((w,),np.array([.25,.5,.75,1,1.5,2]))
