// SPDX-License-Identifier: GPL-3.0-or-later
// Reproduce the tiny synthetic-data proof-of-concept model. Not a production model.
function trainTinyModel(){
  function rng(seed){return ()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed/4294967296;}}
  const rand=rng(82173), testRand=rng(772817);
  const clamp=x=>Math.max(0,Math.min(1,x));
  function sample(r){
    let a=r()*Math.PI*2, dx=Math.cos(a),dy=Math.sin(a),offset=(r()-.5)*5, slope=.5+r()*3, base=.2+r()*.6, contrast=(r()-.5)*.8, wave=r()*.18,f=.15+r()*1.2,phase=r()*6.28;
    let hr=Array.from({length:36},(_,i)=>{let x=i%6-2.5,y=Math.floor(i/6)-2.5;return clamp(base+contrast*Math.tanh((x*dx+y*dy-offset)*slope)+wave*Math.sin((x*dy-y*dx)*f+phase));});
    let low=Array.from({length:9},(_,i)=>{let x=(i%3)*2,y=Math.floor(i/3)*2,k=y*6+x;return (hr[k]+hr[k+1]+hr[k+6]+hr[k+7])*.25;});
    return {x:low.map(v=>v-low[4]),c:low[4],y:[hr[14],hr[15],hr[20],hr[21]],low};
  }
  let w=Array.from({length:116},()=> (rand()-.5)*.16),m=w.map(()=>0),v=w.map(()=>0);
  function forward(s){let h=Array.from({length:8},(_,j)=>{let k=j*10,z=w[k+9];for(let i=0;i<9;i++)z+=w[k+i]*s.x[i];return Math.max(0,z)});let y=Array.from({length:4},(_,j)=>{let k=80+j*9,z=w[k+8]+s.c;for(let i=0;i<8;i++)z+=w[k+i]*h[i];return z});return {h,y}}
  for(let step=1;step<=2500;step++){let g=w.map(()=>0);for(let b=0;b<24;b++){let s=sample(rand),{h,y}=forward(s),dh=Array(8).fill(0);for(let p=0;p<4;p++){let k=80+p*9,e=(y[p]-s.y[p])/96;g[k+8]+=e;for(let j=0;j<8;j++){g[k+j]+=e*h[j];dh[j]+=e*w[k+j]}}for(let j=0;j<8;j++){if(h[j]<=0)continue;let k=j*10;g[k+9]+=dh[j];for(let i=0;i<9;i++)g[k+i]+=dh[j]*s.x[i]}}for(let i=0;i<w.length;i++){m[i]=.9*m[i]+.1*g[i];v[i]=.999*v[i]+.001*g[i]*g[i];w[i]-=.003*(m[i]/(1-.9**step))/(Math.sqrt(v[i]/(1-.999**step))+1e-8)}}
  let mse=[0,0,0];for(let b=0;b<2048;b++){let s=sample(testRand),{y}=forward(s);for(let p=0;p<4;p++){let hx=p%2?1:-1,hy=p>=2?1:-1;let bil=s.c*.5625+s.low[4+hx]*.1875+s.low[4+hy*3]*.1875+s.low[4+hx+hy*3]*.0625;for(let [i,val] of [s.c,bil,clamp(y[p])].entries())mse[i]+=(val-s.y[p])**2/8192}}
  return {w,mse};
}
const result = trainTinyModel();
console.error("Held-out procedural MSE (nearest, bilinear, model):", result.mse);
console.log("#pragma once\n// Original synthetic-data trained 9 -> 8 ReLU -> 4 residual network.\n// Regenerate with node scripts/train_tiny_luma_model.js. No third-party weights.\ninline constexpr float kTinyLumaWeights[116] = {\n" + result.w.map((v,i)=>v.toFixed(9)+"f"+(i===115?"":",")+(i%8===7?"\n":" ")).join("") + "\n};");
