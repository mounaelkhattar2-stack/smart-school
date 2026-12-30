import fs from 'node:fs';
import path from 'node:path';
const root=process.cwd();
const source=path.join(root,'public');
const out=path.join(root,'dist');
const readEnvFile = file => {
  if (!fs.existsSync(file)) return {};
  return Object.fromEntries(fs.readFileSync(file,'utf8').split(/\r?\n/).map(line=>line.trim()).filter(line=>line && !line.startsWith('#')).map(line=>{const i=line.indexOf('=');return i>0?[line.slice(0,i).trim(),line.slice(i+1).trim().replace(/^['"]|['"]$/g,'')]:['',''];}).filter(([k])=>k));
};
const env={...readEnvFile(path.join(root,'.env')),...process.env};
const url=env.SMART_SCHOOL_TEST_SUPABASE_URL||'';
const key=env.SMART_SCHOOL_TEST_SUPABASE_PUBLISHABLE_KEY||'';
const ref=env.SMART_SCHOOL_TEST_PROJECT_REF||'';
let parsed=null;try{parsed=new URL(url);}catch{}
const safe=Boolean(parsed&&parsed.protocol==='https:'&&parsed.hostname===`${ref}.supabase.co`&&ref!=='dnkaxkxncgnrgijrmstx'&&!url.toLowerCase().includes('mounaelkhattar2-stack')&&key);
const config=`window.SMART_SCHOOL_TEST_CONFIG=${JSON.stringify({environment:'TEST',url:safe?url:'',publishableKey:safe?key:''})};\n`;
fs.rmSync(out,{recursive:true,force:true});
fs.cpSync(source,out,{recursive:true});
fs.writeFileSync(path.join(out,'supabase-config.js'),config);
for(const [dir,file] of [['admin','admin.html'],['parent','parent.html'],['teacher','enseignant.html'],['change-password','change-password.html']]){const target=path.join(out,dir);fs.mkdirSync(target,{recursive:true});fs.copyFileSync(path.join(source,file),path.join(target,'index.html'));}
fs.writeFileSync(path.join(out,'.nojekyll'),'');
console.log(`SMART SCHOOL TEST website build complete: five routes emitted; TEST backend ${safe?'configured':'unconfigured and fail-closed'}.`);
