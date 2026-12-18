import json, numpy as np
from scipy import optimize
al=.00393
for w in ("right","left"):
    d=json.load(open("data/heat_%s.json"%w)); r=[x for x in d["rows"] if x[0] in("heat","cool")]; t=np.array([x[1] for x in r]); R=np.array([x[5] for x in r]); h=np.array([x[0]=="heat" for x in r]); B=np.array([x[8] for x in r]); t0=t[0]-12; t=t-t0; te=t[h][-1]; R0=d["first"]["resistance"]; pr=np.array([x[2] for x in d["rows"] if x[0]=="probe"])
    rise=lambda R,T0:(R/R0-1)/(al/(1+al*(T0-25)))
    T0=d["first"]["temperature"]; y=rise(R,T0); P=1.5*R[h].mean()*100
    print("==",w,d["why"],"%.1f W, heated %.0f s, cooled %.0f s, R0 %.5f+-%.5f, rise at the end %.1f, after cooling %.1f"%(P,te,t[-1]-te,R0,pr.std(ddof=1)/len(pr)**.5,y[h][-5:].mean(),y[-5:].mean()))
    # one mass
    def one(q,t): C,Rt,o=q; tau=C*Rt; up=P*Rt*(1-np.exp(-np.minimum(t,te)/tau)); return o+np.where(t<=te,up,P*Rt*(1-np.exp(-te/tau))*np.exp(-(t-te)/tau))
    # two masses: copper and the rest
    def two(q,t):
        C1,R1,C2,R2,o=q; A=np.array([[-1/(R1*C1),1/(R1*C1)],[1/(R1*C2),-(1/R1+1/R2)/C2]]); b=np.array([P/C1,0]); W,V=np.linalg.eig(A); Vi=np.linalg.inv(V); inf=-np.linalg.solve(A,b)
        f=lambda x0,xi,s: (xi[:,None]+(V@(np.exp(np.outer(W,s))*(Vi@(x0-xi))[:,None]))).real
        a=f(np.zeros(2),inf,np.minimum(t,te))[0]; xe=f(np.zeros(2),inf,np.array([te]))[:,0]; c=f(xe,np.zeros(2),np.maximum(t-te,0))[0]; return o+np.where(t<=te,a,c)
    for n,m,q0,lo,hi in (("one",one,[900,1.5,0],[50,.05,-15],[1e4,50,15]),("two",two,[100,.3,900,1.5,0],[5,.01,50,.05,-15],[2000,5,1e4,50,15])):
        s=optimize.least_squares(lambda q:m(q,t)-y,q0,bounds=(lo,hi),x_scale=np.maximum(np.abs(q0),1),loss="soft_l1",f_scale=1.5); e=m(s.x,t)-y; J=s.jac; sd=np.sqrt(np.diag(np.linalg.pinv(J.T@J))*(e@e)/(len(e)-len(q0)))
        print("  %s: "%n+"  ".join("%.3g+-%.2g"%(a,b) for a,b in zip(s.x,sd)),"rms %.2f C"%np.sqrt(np.mean(e**2)), "tau %.0f min, %.2f K/W"%((s.x[0]*s.x[1]/60,s.x[1]) if n=="one" else ((s.x[2]*s.x[3])/60,s.x[1]+s.x[3])))
    print("  board: start %.1f end of heating %.1f, 2 min later %.1f, end %.1f"%(B[0],B[h][-1],B[np.argmin(abs(t-te-120))],B[-1]))
    d["fit"]=None
