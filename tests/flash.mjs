// node tests/flash.mjs <i> <n>   The flash safety test of tests/flash.c on build/viz.wasm (every n-th visual from i), no compiling needed.
import fs from 'fs';const [I,N]=process.argv.slice(2).map(Number);const x=new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync('build/viz.wasm')),{}).exports;x.init();
const str=p=>{const u=new Uint8Array(x.memory.buffer);let s='';while(u[p])s+=String.fromCharCode(u[p++]);return s},lut=Float32Array.from({length:256},(_,i)=>(i/255)**2.2);let bad=0,n=0,slow=0;
for(let k=I||0;k<x.count();k+=N||1){n++;const e=Array(9).fill(-1),d=Array(9).fill(0),h=Array.from({length:9},()=>[]);let worst=0,whole=0;const T=performance.now();try{
 for(let f=0;f<480;f++){const p=x.frame(k,20+f/30,0),u=new Uint8Array(x.memory.buffer,p,384000),L=new Float64Array(9);for(let y=0;y<240;y+=5)for(let X=0;X<400;X+=5){const o=(y*400+X)*4,q=.2126*lut[u[o]]+.7152*lut[u[o+1]]+.0722*lut[u[o+2]];L[(X/100|0)+(y/120|0)*4]+=q;L[8]+=q}for(let i=0;i<8;i++)L[i]/=480;L[8]/=3840;
  for(let i=0;i<9;i++){const v=L[i];if(f<5){e[i]=v;continue}if(!d[i]){if(Math.abs(v-e[i])>=.1){d[i]=Math.sign(v-e[i]);e[i]=v}}else if((v-e[i])*d[i]>0)e[i]=v;else if(Math.abs(v-e[i])>=.1&&Math.min(v,e[i])<.8){d[i]=-d[i];e[i]=v;h[i].push(f)}const c=h[i].filter(g=>f-g<30).length>>1;if(c>worst)worst=c;if(i===8&&c>whole)whole=c}}}catch(err){console.log(k,str(x.name(k)),'STOPPED',err.message);bad++;break}
 if(worst>3){bad++;console.log(k,str(x.set(k)),'/',str(x.name(k)),'flashes a second',worst,'whole picture',whole,'TOO MANY')}}
console.log('checked',n,'over the limit',bad);process.exit(bad?1:0);
