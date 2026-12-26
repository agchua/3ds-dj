// The lessons of the animated guide and the player that acts them out on the real program. Used by guide.html and tests/guide.mjs.
const K={A:1,B:2,SELECT:4,START:8,RIGHT:16,LEFT:32,UP:64,DOWN:128,R:256,L:512,X:1024,Y:2048};
// Actions: [tap,x,y] [double,x,y] [hold,x,y,s] [drag,x1,y1,x2,y2,s] [swirl,x,y,rx,ry,s] [key,bits,s] [pad,x,y,s] [point,x,y,s] [wait,s] [loaded,deck] [changed] (until the top picture changes)
const menu=(x,y)=>['tap',x,y],dj=i=>['tap',67+i*46,226],play=i=>['tap',64+i*39,226];
const bothOn=[menu(41,68),dj(0),['key',K.DOWN],['wait',.6],['key',K.X],['key',K.B],['wait',1.2]];
const LESSONS=[
{id:'load',name:'Load two tracks',fresh:1,steps:[
 ['DJ3 opens on this menu. Tap DJ.',['wait',.8],menu(41,68)],
 ['Tap MUSIC to see the tracks in the music folder of your SD card.',dj(5)],
 ['Tap a track to select it.',['tap',90,55]],
 ['Press Y to load it on deck A.',['key',K.Y],['loaded',0]],
 ['Select another track and press A to load it on deck B.',['tap',90,83],['key',K.A],['loaded',1]],
 ['On your 3DS, PREPARE converts a whole folder in advance, so every song in it loads at once.',['point',287,166,2]],
 ['Tap DECKS. DJ3 has worked out the tempo, the beats and the key of both.',dj(0),['wait',2]]]},
{id:'mix',name:'Your first mix',setup:[menu(41,68),dj(0)],steps:[
 ['Deck A is orange. The D-pad controls it: press down to play.',['key',K.DOWN],['wait',3]],
 ['Deck B is blue and uses A, B, X and Y. Press X to match its tempo to deck A.',['key',K.X],['wait',1.5]],
 ['Press B to play deck B. It comes in on the beat.',['key',K.B],['wait',4]],
 ['Tap MIXER to see the crossfader at the bottom.',dj(1),['wait',.6]],
 ['Push the circle pad right to fade over to deck B.',['pad',1,0,1.8],['wait',2]],
 ['Press D-pad down to stop deck A. Deck B plays on.',['key',K.DOWN],['wait',2.5]]]},
{id:'mixer',name:'Shape the sound',setup:[...bothOn,dj(1)],steps:[
 ['Each deck has its own channel. Drag the tall fader for its level.',['drag',43,34,43,95,1.4],['wait',.6],['drag',43,95,43,34,1]],
 ['Drag LOW down to take the bass out of deck A, so the two basses do not clash.',['drag',17,121,17,190,1.6],['wait',1.5]],
 ['Double tap a knob to put it back.',['double',17,121],['wait',.8]],
 ['The second column is deck B. Drag its FILT down to remove highs, up to remove lows.',['drag',81,157,81,205,1.5],['wait',.6],['drag',81,157,81,70,2.2],['wait',.6],['double',81,157]],
 ['Tap RECORD to save your mix on the SD card. Tap STOP when you are done.',['tap',287,160],['wait',3],['tap',287,160],['wait',1]]]},
{id:'loops',name:'Cues and loops',setup:[menu(41,68),dj(0),['key',K.DOWN],['wait',2],dj(2)],steps:[
 ['On LOOPS, tap an empty number to store the spot that is playing.',['tap',20,31],['wait',2]],
 ['Store a second spot a little later.',['tap',59,31],['wait',2.5]],
 ['Tap a stored number to jump back to it.',['tap',20,31],['wait',2.5]],
 ['D-pad right repeats 4 beats. Press it again to go on.',['key',K.RIGHT],['wait',4],['key',K.RIGHT],['wait',1.5]],
 ['Hold L and press up to jump to cue 1 from any page.',['key',K.L|K.UP,.3],['wait',2]]]},
{id:'fx',name:'Effects and tricks',setup:[...bothOn,dj(4)],steps:[
 ['On FX, choose an effect.',['tap',26,65],['wait',.5]],
 ['Touch the square to switch it on. Slide to change it, let go to end it.',['swirl',240,68,55,36,4],['wait',1]],
 ['A and B choose which decks it works on.',['tap',47,163],['wait',.8]],
 ['Try another one: CRUSH.',['tap',78,97],['swirl',240,68,55,36,3],['wait',.6]],
 ['TRICKS has key lock, reverse and brake. Here is REVERSE on deck A.',dj(3),['tap',39,63],['wait',2],['tap',39,63],['wait',1]]]},
{id:'auto',name:'Auto DJ',setup:[menu(41,68),dj(5)],steps:[
 ['No hands free? On MUSIC, tap AUTO DJ.',['tap',287,194],['wait',2]],
 ['Tap DECKS and watch: it starts a track and gets the next one ready.',dj(0),['wait',6]],
 ['Go back to MUSIC and tap AUTO DJ again to take over yourself.',dj(5),['tap',287,194],['wait',1.5]]]},
{id:'synth',name:'Play the synths',steps:[
 ['Tap SYNTH in the menu.',menu(120,68),['wait',.4]],
 ['Play the keys with a finger or the stylus.',['hold',72,190,.45],['hold',104,190,.45],['hold',136,190,.45],['hold',200,190,.8]],
 ['SCALE keeps you in key. Tap it, choose Pentatonic, then DONE.',['tap',140,60],['tap',59,110],['tap',285,217],['wait',.5]],
 ['Now you can slide anywhere and it sounds right.',['drag',30,190,290,190,2.2],['wait',.4]],
 ['ARP plays a pattern while you hold a key. Tap ARP, UP, then DONE.',['tap',214,60],['tap',160,62],['tap',285,193],['hold',72,190,3]],
 ['There are four instruments. Here are FM and ACID.',['tap',60,30],['hold',104,190,.8],['tap',100,30],['hold',104,190,1.6]],
 ['On XY, one finger plays and shapes the sound at once.',play(1),['swirl',160,110,100,50,4]]]},
{id:'beat',name:'Build a beat',steps:[
 ['Tap SEQUENCE, then PLAY pattern. A house beat is already there.',menu(278,68),['tap',231,30],['wait',3]],
 ['Choose the drum you want to change, here SNARE.',['tap',60,160],['wait',.8]],
 ['Tap steps 5 and 13. That puts the snare on beats two and four.',['tap',180,93],['tap',180,125],['wait',3.5]],
 ['Hold a step to change only that one. Drag PITCH, then tap DONE.',['hold',180,93,.9],['drag',127,146,185,146,1],['wait',.5],['tap',282,215],['wait',3]],
 ['To keep your beat, tap TOOLS, then SAVE.',['tap',299,61],['wait',.8],['tap',120,208],['wait',1.6]]]},
{id:'patterns',name:'Several patterns, and deleting',fresh:true,steps:[
 ['There are 16 patterns. In SEQUENCE, tap P1 to see them all.',menu(278,68),['tap',231,30],['wait',.5],['tap',47,61],['wait',1.2]],
 ['NEW goes to the next empty one, at the next bar. Record there, or tap steps.',['tap',60,142],['wait',2.6]],
 ['Tap a number to go to that pattern.',['tap',30,70],['wait',2.6]],
 ['COPY puts this pattern into an empty one, so you can change the copy.',['tap',160,142],['wait',2.6]],
 ['DELETE empties the pattern you are in. UNDO brings it back.',['tap',260,142],['wait',.9],['tap',216,145],['wait',1.4]],
 ['ONLY DRUM leaves the other parts as they are. SAVE keeps everything for the next time.',['tap',235,36],['wait',1],['tap',160,178],['wait',1.2]]]},
{id:'punch',name:'Punch effects',setup:[menu(278,68),['tap',231,30],['wait',.5]],steps:[
 ['A pattern is playing. Tap PUNCH.',play(6),['wait',.6]],
 ['Hold a field to use its effect, let go to end it. This one is LOOP 16.',['hold',30,35,2],['wait',.8]],
 ['Try STUTTER, OCT UP and SCRATCH.',['hold',30,133,1.8],['hold',150,84,1.8],['hold',150,133,1.8],['wait',.6]],
 ['They work on the synths, drums and pads. The decks play on unchanged.',['wait',1.5]]]},
{id:'sample',name:'Sample a deck',setup:[menu(41,68),dj(0),['key',K.DOWN],['wait',1.5],['key',K.START]],steps:[
 ['Deck A is playing. Tap PADS, then SAMPLE.',menu(200,68),play(4),['wait',.5]],
 ['Tap the source until it says DECK A.',['tap',232,64],['wait',.8]],
 ['Tap GRAB. The last beats of the deck are now on pad 1.',['tap',260,97],['wait',1.2]],
 ['Stop the deck with D-pad down, then tap pad 1 to hear it.',['key',K.DOWN],['wait',.5],['tap',25,186],['wait',2.5]],
 ['CHOP shows the take as a picture.',['tap',230,130],['wait',.8]],
 ['BY HITS puts a cut at every hit. Tap the picture to add a cut, drag a number to move it.',['tap',95,155],['wait',2]],
 ['MAKE PADS puts each part on its own pad, in a bank that is still empty.',['tap',185,190],['wait',1]],
 ['Play the pieces in any order.',['tap',74,186],['tap',25,186],['tap',123,186],['tap',74,186],['tap',25,186],['wait',1]]]},
{id:'kits',name:'Kits and banks',steps:[
 ['There are 8 banks of 16 pads. Tap PADS, then BANK A, and choose B.',menu(200,68),['tap',230,195],['wait',.5],['tap',120,85],['wait',.5]],
 ['Tap KIT and choose one of 13. This is KULINTANG.',['tap',290,130],['wait',.5],['tap',160,108],['wait',2],['tap',285,217],['wait',.4]],
 ['Play it.',['tap',25,186],['tap',123,186],['tap',74,137],['tap',172,137],['tap',123,88],['wait',1]],
 ['REPEAT plays a held pad again and again, in time. Tap it, choose 1/16 and hold a pad.',['tap',290,195],['wait',.4],['tap',270,90],['hold',74,137,2],['wait',.5]],
 ['Tap REPEAT again to switch it off.',['tap',290,195],['wait',.5]],
 ['UNDO is in the BANK box. It takes back the last change of the pads.',['tap',230,195],['wait',.5],['tap',60,180],['wait',.8],['tap',285,183],['wait',.8]]]},
{id:'keep',name:'Keep what you played',setup:[menu(278,68),['tap',231,30],['wait',6],['key',K.START]],steps:[
 ['A beat is playing. DJ3 always remembers the last 20 seconds, even without recording.',menu(200,68),['wait',1]],
 ['Tap KEEP.',['tap',300,97],['wait',.8]],
 ['Choose 1 BAR. The cut is exactly in time.',['tap',45,70],['wait',1]],
 ['The bar is now on this pad, ready to play or to chop.',['tap',25,186],['wait',2.5]]]},
{id:'longer',name:'Longer and looser',setup:[menu(278,68),['tap',231,30],['wait',.5]],steps:[
 ['Tap the number of steps. A pattern can be up to 128 steps long, that is 8 bars.',['tap',115,61],['wait',.8]],
 ['DOUBLE makes it twice as long, with a copy in the second half.',['tap',70,137],['wait',1]],
 ['TIMING keeps the small delays of your hands when you record. At 0 all is exactly on the grid.',['drag',17,176,170,176,1.3],['tap',285,199],['wait',.5]],
 ['Knobs can be recorded too. Tap REC, then SOUND and DRUM, and turn CUT.',['tap',290,30],play(2),['tap',140,30],['drag',32,80,32,48,1.6],['drag',32,48,32,80,1.6],['wait',1]],
 ['TOOLS has UNDO for the patterns, and KNOBS to forget the recorded moves.',play(5),['tap',299,61],['point',47,173,1.2],['point',195,173,1.2],['wait',.6]]]},
{id:'visuals',name:'Change the picture',setup:[...bothOn,['key',K.START]],steps:[
 ['Tap VISUALS. The list has all 116 pictures for the top screen.',menu(41,155),['wait',.6]],
 ['Tap a name to show it.',['tap',100,45],['wait',2.8]],
 ['The arrows jump from set to set.',['tap',304,33],['wait',.5],['tap',304,33],['wait',.5],['tap',100,45],['wait',3]],
 ['Tap a star to mark a favourite.',['tap',211,45],['wait',1]],
 ['NEXT shows the next one in the list.',['tap',288,72],['wait',3]],
 ['AUTO moves on by itself every 8 bars of the music.',['tap',288,111],['changed'],['wait',2]]]},
{id:'output',name:'Headphones and other gear',steps:[
 ['Tap SETTINGS. It opens on OUTPUT.',menu(199,155),['wait',.6]],
 ['Stereo is right for normal headphones and speakers.',['point',150,33,1.2]],
 ['Split cue needs a DJ split cable: the mix is on the left, your preview on the right.',['tap',150,68],['wait',2]],
 ['Sync pulse sends clicks to a Volca or Pocket Operator. MIDI is for the small bridge box.',['tap',150,103],['wait',1.4],['tap',150,138],['wait',1.4]],
 ['Never listen to the right side in those two modes, it is loud. Go back to Stereo first.',['tap',150,33],['wait',1.4]],
 ['PANIC ends notes and effects that hang. The decks play on.',['tap',52,185],['wait',1.4]]]},
{id:'fm1',name:'Play an M-VAVE FM-1',steps:[
 ['With the dongle on the headphone socket: SETTINGS, then MIDI.',menu(199,155),['wait',.4],['tap',150,138],['wait',.8]],
 ['FM-1 opens the page for the synth.',['tap',262,226],['wait',.8]],
 ['LINK has the channels, the same as on the synth. FM PART PLAYS IT lets KEYS and SEQ play it.',['tap',290,34],['wait',1],['tap',250,114],['wait',1.2],['tap',290,34],['wait',.4]],
 ['Plus and minus choose one of its 128 voices, BANK jumps by 32.',['tap',177,34],['wait',.4],['tap',177,34],['wait',.4],['tap',25,34],['wait',.8]],
 ['The six effects have a tab each. Switch the filter on and drag Cutoff.',['tap',100,70],['wait',.4],['tap',35,130],['wait',.4],['drag',300,150,150,150,1.4],['drag',150,150,270,150,1.2],['wait',.4]],
 ['PLAY has pitch bend, which springs back, and the mod wheel.',['tap',20,70],['wait',.3],['drag',190,105,280,105,1.2],['wait',.5],['drag',84,135,220,135,1.2],['wait',.4]],
 ['SILENCE ends notes that hang. The page shows what was sent last, the synth cannot answer.',['tap',230,34],['wait',1.2]]]},
{id:'leave',name:'Leave DJ3',setup:[menu(41,68),dj(0)],steps:[
 ['START brings you back to the menu from any page.',['key',K.START],['wait',1]],
 ['Tap POWER.',['tap',278,155],['wait',.8]],
 ['BACK TO THE SYSTEM closes DJ3. Stop a recording first, or its end may be lost.',['point',160,41,3]]]}
];
// Acts out one lesson. next(dt) gives what the hands do now: {k,cx,cy,t,x,y} for the program and {fx,fy,soon} for the drawing of the finger and the button about to be pressed.
const READ=s=>Math.max(1.2,s.split(' ').length*.27);
class Acting{
 constructor(les,app,setup){this.l=les;this.app=app;this.steps=setup?[['',...(les.setup||[])]]:les.steps;this.quick=!!setup;this.s=-1;this.fast=false;this.fx=160;this.fy=120;this.show=0;this.nextStep()}
 nextStep(){this.s++;this.done=this.s>=this.steps.length;if(this.done)return;const st=this.steps[this.s];this.q=st.slice(1).flatMap(a=>a[0]==='double'?[['tap',a[1],a[2],.05],['tap',a[1],a[2],.05,1]]:[a]);if(!this.quick)this.q.unshift(['wait',READ(st[0])]);this.i=0;this.t=0;this.lead=null}
 next(dt){const o={k:0,cx:0,cy:0,t:0,x:0,y:0,soon:0,sx:0};if(this.done)return this.out(o);const a=this.q[this.i];
  if(!a){this.nextStep();return this.out(o)}
  this.t+=dt;const op=a[0],touch=/tap|hold|drag|swirl|point/.test(op),pre=this.quick||this.fast&&!(a[4]===1)?.1:a[4]===1&&op==='tap'?.08:touch?.75:op==='key'||op==='pad'?.7:0;
  if(this.lead===null)this.lead=[this.fx,this.fy];
  const go=(x,y)=>{this.fx=x;this.fy=y};
  if(this.t<pre){if(touch){const u=this.t/pre,e=u*u*(3-2*u),b=op==='swirl'?[a[1]+a[3],a[2]]:[a[1],a[2]];go(this.lead[0]+(b[0]-this.lead[0])*e,this.lead[1]+(b[1]-this.lead[1])*e);this.show=1}else{if(op==='key')o.soon=a[1];if(op==='pad')o.sx=a[1];this.show=0}return this.out(o)}
  const t=this.t-pre;let len;
  if(op==='tap'){len=a[3]||.14;go(a[1],a[2]);if(t<len)o.t=1;len+=a[4]===1||a[3]?.06:.35}
  else if(op==='point'){len=a[3];go(a[1],a[2])}
  else if(op==='hold'){len=a[3];go(a[1],a[2]);if(t<len)o.t=1;len+=.12}
  else if(op==='drag'){len=a[5];const u=Math.min(1,t/len);go(a[1]+(a[3]-a[1])*u,a[2]+(a[4]-a[2])*u);if(t<len)o.t=1;len+=.25}
  else if(op==='swirl'){len=a[5];const w=t*2.2;go(a[1]+a[3]*Math.cos(w),a[2]+a[4]*Math.sin(w));if(t<len)o.t=1;len+=.25}
  else if(op==='key'){len=a[2]||.16;if(t<len)o.k=a[1];len+=.3}
  else if(op==='pad'){len=a[3];if(t<len){o.cx=a[1]*150|0;o.cy=a[2]*150|0}len+=.2}
  else if(op==='wait'){len=this.fast?Math.min(a[1],.3):a[1];if(len>.7)this.show=0}
  else if(op==='loaded')len=this.app.state(a[1])===2?0:1e9;
  else if(op==='changed'){const n=this.app.title();this.old??=n;len=this.fast||this.old!==n?0:40}
  if(t>=len){this.i++;this.t=0;this.lead=null}
  return this.out(o)}
 out(o){o.x=Math.max(0,Math.min(319,this.fx|0));o.y=Math.max(0,Math.min(239,this.fy|0));o.fx=this.fx;o.fy=this.fy;o.finger=this.show;return o}
}
// One running copy of the program. The clock is ours, so a lesson can be paused, repeated and wound forward.
class Machine{
 constructor(mod){this.us=1e6;const i=new WebAssembly.Instance(mod,{env:{now:()=>this.us}});this.x=i.exports;this.own=this.x.memory.buffer.byteLength;this.x.init();this.owed=0;this.ready=false;this.idle={k:0,cx:0,cy:0,t:0,x:0,y:0}}
 state(d){return this.x.state(d)} title(){return this.x.title()}
 load(){this.x.load(0,0);this.x.load(1,1)}
 prepare(ms){const e=performance.now()+ms;while(!this.ready&&performance.now()<e){this.x.work();this.us+=100;if(this.x.state(0)===2&&this.x.state(1)===2){for(let i=0;i<20;i++)this.run(1/60,this.idle);this.save();this.ready=true}}return this.ready}
 // Only the program's own memory is kept: the pages added later hold the songs, and those do not change.
 save(){this.kept=new Uint8Array(this.x.memory.buffer,0,this.own).slice();this.at=this.us}
 back(){new Uint8Array(this.x.memory.buffer,0,this.own).set(this.kept);this.us=this.at;this.owed=0}
 run(dt,i,sound=true,ms=6){const x=this.x;this.us+=dt*1e6;if(sound){this.owed+=dt*32728;while(this.owed>=256){x.audio(256);this.owed-=256}}const e=performance.now()+ms;while(performance.now()<e&&x.work());x.key(i.k,i.cx,i.cy,i.t,i.x,i.y);x.frame()}
}
// Brings a machine to the start of a lesson, or of one of its steps.
function begin(m,les,step=0){if(!les.fresh)m.back();const go=(a,end)=>{let n=0;while(!end(a)&&n++<9000)m.run(1/30,a.next(1/30),true,les.fresh?30:3)};if(les.setup)go(new Acting(les,m,true),a=>a.done);const a=new Acting(les,m);if(step){a.fast=true;go(a,a=>a.s>=step||a.done);a.fast=false}return a}
