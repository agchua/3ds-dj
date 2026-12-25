// node tools/build_catalogue.mjs   Lays the stills of tools/stills.mjs out as docs/visuals.pdf (A4). Writes the PDF itself, no library needed.
import fs from 'fs';import zlib from 'zlib';const D='build/stills/',OUT='docs/visuals.pdf';
const V=fs.readdirSync(D).filter(f=>f.endsWith('.json')).map(f=>JSON.parse(fs.readFileSync(D+f))).sort((a,b)=>a.k-b.k),sets=[];
for(const v of V){let s=sets.find(q=>q.name===v.set);if(!s)sets.push(s={name:v.set,v:[]});s.v.push(v)}
for(const s of sets)s.credit=s.v.every(v=>v.credit===s.v[0].credit)?s.v[0].credit:'';
const obj=[];const add=b=>{obj.push(b);return obj.length},stream=(d,b)=>{const z=zlib.deflateSync(b,{level:9});return Buffer.concat([Buffer.from(`<< ${d} /Filter /FlateDecode /Length ${z.length} >>\nstream\n`),z,Buffer.from('\nendstream')])};
const cat=add(''),tree=add(''),F1=add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>'),F2=add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>');
for(const v of V)v.o=add(stream('/Type /XObject /Subtype /Image /Width 400 /Height 240 /ColorSpace /DeviceRGB /BitsPerComponent 8',fs.readFileSync(`${D}${v.k}.rgb`)));
const W=595.28,H=841.89,M=36,CW=247,GAP=W-2*M-2*CW,CH=CW*.6,ROW=CH+29,esc=s=>s.replace(/[\\()]/g,'\\$&'),cap=s=>s?s[0].toUpperCase()+s.slice(1):s;
const pages=[];let P,y;const page=()=>{P={c:'',im:new Set(),links:[],id:add(''),n:pages.length+1};pages.push(P);y=M};
const text=(x,ty,s,z,b,g)=>P.c+=`BT /F${b?2:1} ${z} Tf ${g} g ${x.toFixed(2)} ${(H-ty).toFixed(2)} Td (${esc(s)}) Tj ET\n`,pic=(v,x,ty,w)=>{P.im.add(v.o);P.c+=`q ${w.toFixed(2)} 0 0 ${(w*.6).toFixed(2)} ${x.toFixed(2)} ${(H-ty-w*.6).toFixed(2)} cm /I${v.o} Do Q\n`};
page();text(M,86,'DJ3 visualizers',34,1,.08);text(M,112,`${V.length} pictures in ${sets.length} sets, drawn live from the music, made for the Nintendo 3DS`,12,0,.35);
const cover=[0,11,24,33,45,56,66,77,88,102,111,113].map(k=>V[k]).filter(Boolean),cw=(W-2*M-2*8)/3;cover.forEach((v,i)=>pic(v,M+i%3*(cw+8),136+(i/3|0)*(cw*.6+8),cw));const cy=136+4*(cw*.6+8)+26,C=P;
page();let first=true;for(const s of sets){if(!first)y+=12;if(y+44+ROW>H-M-14)page();first=false;s.p=P;s.y=y;text(M,y+18,s.name,18,1,.08);if(s.credit)text(M,y+33,cap(s.credit),9.5,0,.4);y+=s.credit?42:28;
 for(let i=0;i<s.v.length;i+=2){if(y+ROW>H-M-14)page();s.v.slice(i,i+2).forEach((v,j)=>{const x=M+j*(CW+GAP);pic(v,x,y,CW);text(x,y+CH+13,v.name,10,1,.1);if(!s.credit&&v.credit)text(x,y+CH+24,cap(v.credit),8,0,.4)});y+=ROW}}
P=C;sets.forEach((s,i)=>{const col=i%2,x=M+col*(CW+GAP),ty=cy+(i/2|0)*20;text(x,ty,s.name,11,1,.1);text(x+150,ty,`${s.v.length} pictures, page ${s.p.n}`,10,0,.4);P.links.push([x,ty-13,x+CW,ty+6,s])});
text(M,H-M,'Stills from the built-in demo music. On the console everything moves with the tracks, synths and pads that are playing.',8.5,0,.45);
for(const p of pages){P=p;if(p.n>1)text(W-M-14,H-M+6,String(p.n),9,0,.45);const c=add(stream('',Buffer.from(p.c,'latin1'))),an=p.links.map(([a,b,c2,d,s])=>add(`<< /Type /Annot /Subtype /Link /Border [0 0 0] /Rect [${a.toFixed(1)} ${(H-d).toFixed(1)} ${c2.toFixed(1)} ${(H-b).toFixed(1)}] /Dest [${s.p.id} 0 R /XYZ 0 ${(H-s.y+8).toFixed(1)} null] >>`));
 obj[p.id-1]=`<< /Type /Page /Parent ${tree} 0 R /MediaBox [0 0 ${W} ${H}] /Contents ${c} 0 R /Resources << /Font << /F1 ${F1} 0 R /F2 ${F2} 0 R >> /XObject << ${[...p.im].map(o=>`/I${o} ${o} 0 R`).join(' ')} >> >>${an.length?` /Annots [${an.map(a=>a+' 0 R').join(' ')}]`:''} >>`}
obj[tree-1]=`<< /Type /Pages /Count ${pages.length} /Kids [${pages.map(p=>p.id+' 0 R').join(' ')}] >>`;
const ol=add(''),it=sets.map(()=>add(''));sets.forEach((s,i)=>obj[it[i]-1]=`<< /Title (${esc(s.name)}) /Parent ${ol} 0 R /Dest [${s.p.id} 0 R /XYZ 0 ${(H-s.y+8).toFixed(1)} null]${i?` /Prev ${it[i-1]} 0 R`:''}${i<it.length-1?` /Next ${it[i+1]} 0 R`:''} >>`);
obj[ol-1]=`<< /Type /Outlines /First ${it[0]} 0 R /Last ${it.at(-1)} 0 R /Count ${it.length} >>`;obj[cat-1]=`<< /Type /Catalog /Pages ${tree} 0 R /Outlines ${ol} 0 R /PageMode /UseOutlines /Lang (en) >>`;const info=add('<< /Title (DJ3 visualizers) >>');
const parts=[Buffer.from('%PDF-1.4\n%\xe2\xe3\xcf\xd3\n','latin1')],off=[];let n=parts[0].length;obj.forEach((b,i)=>{const q=Buffer.concat([Buffer.from(`${i+1} 0 obj\n`),Buffer.isBuffer(b)?b:Buffer.from(b,'latin1'),Buffer.from('\nendobj\n')]);off.push(n);n+=q.length;parts.push(q)});
parts.push(Buffer.from(`xref\n0 ${obj.length+1}\n0000000000 65535 f \n${off.map(o=>String(o).padStart(10,'0')+' 00000 n \n').join('')}trailer\n<< /Size ${obj.length+1} /Root ${cat} 0 R /Info ${info} 0 R >>\nstartxref\n${n}\n%%EOF\n`));
fs.writeFileSync(OUT,Buffer.concat(parts));console.log(OUT,pages.length,'pages',V.length,'pictures',fs.statSync(OUT).size,'bytes');sets.forEach(s=>console.log(s.name,s.v.length,'page',s.p.n));
