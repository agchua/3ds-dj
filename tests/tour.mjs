// node tests/tour.mjs   Opens every page of the touch interface with taps (build/device.wasm); writes out/dev_<page>_{top,bot}.ppm via device.mjs
import {spawnSync} from 'child_process';import fs from 'fs';
const H=[0,0,8],x=i=>27+i*53,y=231,t=(n,i)=>[n,x(i),y];
const S=[['dj',41,68],t('mixer',1),t('loops',2),t('tricks',3),t('fx',4),t('music',5),['h1',-1,0,8],['keys',120,68],t('xy',1),t('sound',2),t('drums',3),t('sample',4),t('seq',5),['h2',-1,0,8],['vis',41,155],['h3',-1,0,8],['out',199,155],t('prefs',1),t('grid',2),t('clock',3),t('midi',4),t('help',5),['h4',-1,0,8],['apps',120,155],['h5',-1,0,8],['power',278,155]];
const r=spawnSync(process.execPath,['tests/device.mjs',JSON.stringify(S)],{encoding:'utf8'});console.log(r.stdout,r.stderr);
const keep=S.map(s=>s[0]).filter(n=>!/^h\d/.test(n));fs.writeFileSync('out/tour.txt',keep.join(' '));
