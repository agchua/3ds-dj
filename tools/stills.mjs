// node tools/stills.mjs <i> <n>   One good still of every n-th visual from i, for tools/build_catalogue.mjs. Runs each for 12 s of demo music and keeps the richest moment.
import fs from 'fs';const [I,N]=process.argv.slice(2).map(Number),D='build/stills/';fs.mkdirSync(D,{recursive:true});
const x=new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync('build/viz.wasm')),{}).exports;x.init();
const str=p=>{const u=new Uint8Array(x.memory.buffer),b=[];while(u[p])b.push(u[p++]);return Buffer.from(b).toString('utf8')};
for(let k=I;k<x.count();k+=N){let best=-1,at=0,img;for(let f=0;f<360;f++){const t=16+f/30,p=x.frame(k,t,0);if(f<60||f%10)continue;const u=new Uint8Array(x.memory.buffer,p,384000);
  let s=0,q=0,g=0,c=0,n=0,hot=0;for(let y=2;y<238;y+=3)for(let X=2;X<398;X+=3){const o=(y*400+X)*4,L=.3*u[o]+.59*u[o+1]+.11*u[o+2],r=o+8,d=o+3200,Lr=.3*u[r]+.59*u[r+1]+.11*u[r+2],Ld=.3*u[d]+.59*u[d+1]+.11*u[d+2];s+=L;q+=L*L;g+=Math.min(60,Math.abs(L-Lr))+Math.min(60,Math.abs(L-Ld));c+=Math.max(u[o],u[o+1],u[o+2])-Math.min(u[o],u[o+1],u[o+2]);hot+=L>235;n++}
  const m=s/n,sd=Math.sqrt(Math.max(0,q/n-m*m)),v=sd+g/n*1.5+c/n*.5-Math.max(0,45-m)*.7-hot/n*40;if(v>best){best=v;at=t;img=Buffer.from(u)}}
 const rgb=Buffer.alloc(288000);for(let i=0;i<96000;i++){rgb[i*3]=img[i*4];rgb[i*3+1]=img[i*4+1];rgb[i*3+2]=img[i*4+2]}
 fs.writeFileSync(D+k+'.rgb',rgb);fs.writeFileSync(D+k+'.json',JSON.stringify({k,set:str(x.set(k)),name:str(x.name(k)),credit:str(x.credit(k)),t:at,score:best}))}
