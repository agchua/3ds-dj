// node tests/device.mjs   The whole player (build/device.wasm) without a browser: loads two generated songs, plays, mixes, touches the screen; writes out/dev_*.ppm
import fs from 'fs';
const m=new WebAssembly.Module(fs.readFileSync('build/device.wasm'));let fake=0;const T0=performance.now();const x=new WebAssembly.Instance(m,{env:{now:()=>(performance.now()-T0)*1000+fake}}).exports;
const str=p=>{const u=new Uint8Array(x.memory.buffer);let s='';while(u[p])s+=String.fromCharCode(u[p++]);return s};
const ppm=(n,p,w)=>{const u=new Uint8Array(x.memory.buffer,p,w*240*4),o=Buffer.alloc(w*240*3);for(let i=0;i<w*240;i++){o[i*3]=u[i*4];o[i*3+1]=u[i*4+1];o[i*3+2]=u[i*4+2]}fs.writeFileSync(`out/dev_${n}.ppm`,Buffer.concat([Buffer.from(`P6 ${w} 240 255\n`),o]))};
let t=performance.now();x.init();console.log('init ms',(performance.now()-t)|0,'memory MB',x.memory.buffer.byteLength>>20);
const key=(h=0,tx=-1,ty=0)=>x.key(h,0,0,tx>=0?1:0,Math.max(tx,0),ty);
const run=(sec,work=1)=>{let e=0,pk=0,n=0;for(let i=0;i<sec*32728/512;i++){const p=x.audio(512),a=new Int16Array(x.memory.buffer,p,1024);for(const v of a){const q=Math.abs(v);if(q>pk)pk=q;e+=v*v;n++}fake+=15644;if(work)x.work();if(i%2===0)x.frame()}return{peak:pk,rms:Math.sqrt(e/n)|0}};
const shot=n=>{ppm(n+'_top',x.top(),400);ppm(n+'_bot',x.bottom(),320)};
key();run(.3);shot('0start');
t=performance.now();x.load(0,0);x.load(1,1);let k=0;while((x.state(0)!==2||x.state(1)!==2)&&k++<200000){x.work();if(k%200===0)x.audio(256)}console.log('load ms',(performance.now()-t)|0,'states',x.state(0),x.state(1),'steps',k);
x.cmd(1,0,1,1);console.log('play A',run(3),'pos',x.pos(0)|0);t=performance.now();x.cmd(1,1,1,1);console.log('play A+B',run(4),'pos',x.pos(0)|0,x.pos(1)|0,'ms for 4 s',(performance.now()-t)|0);shot('1play');
const pages=process.argv[2]?JSON.parse(process.argv[2]):[];for(const [n,tx,ty,h] of pages){key(h||0,tx,ty);run(.1);key();run(.3);shot(n)}
console.log('title',str(x.title()));
