import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import pg from 'pg';
const env=Object.fromEntries(fs.readFileSync('.env','utf8').split(/\r?\n/).filter(x=>x.trim()&&!x.trim().startsWith('#')).map(line=>{const i=line.indexOf('=');return i<0?['','']:[line.slice(0,i).trim(),line.slice(i+1).trim().replace(/^['"]|['"]$/g,'')]}));
if(!env.DATABASE_URL||!env.SUPABASE_DB_CA_CERT)throw Error('Verified remote database settings are missing.');
const outDir=path.resolve('data/backups');fs.mkdirSync(outDir,{recursive:true});
const file=path.join(outDir,`supabase-public-${new Date().toISOString().replaceAll(':','-')}-${crypto.randomUUID().slice(0,8)}.json`);
const client=new pg.Client({connectionString:env.DATABASE_URL,ssl:{ca:fs.readFileSync(env.SUPABASE_DB_CA_CERT,'utf8'),rejectUnauthorized:true},connectionTimeoutMillis:15000});
try{
 await client.connect();await client.query('begin isolation level repeatable read read only');
 const project=await client.query('select current_database() as database,current_setting(\'server_version\') as version');
 const names=await client.query("select table_name from information_schema.tables where table_schema='public' and table_type='BASE TABLE' order by table_name");
 const tables={};for(const {table_name} of names.rows){const result=await client.query(`select * from public."${table_name.replaceAll('"','""')}"`);tables[table_name]=result.rows;}
 await client.query('commit');
 const contents=JSON.stringify({project:project.rows[0],snapshot_at:new Date().toISOString(),tables});
 fs.writeFileSync(file,contents,{flag:'wx'});
 const saved=fs.readFileSync(file);const parsed=JSON.parse(saved.toString('utf8'));const expected=Object.fromEntries(Object.entries(tables).map(([name,rows])=>[name,rows.length]));
 const actual=Object.fromEntries(Object.entries(parsed.tables).map(([name,rows])=>[name,rows.length]));
 if(JSON.stringify(expected)!==JSON.stringify(actual))throw Error('Backup verification failed: per-table counts differ.');
 const hash=crypto.createHash('sha256').update(saved).digest('hex');console.log(`PASS: remote public table snapshot verified (${names.rowCount} tables, ${Object.values(actual).reduce((a,b)=>a+b,0)} rows).`);console.log(`Backup: ${file}`);console.log(`SHA-256: ${hash}`);
}catch(error){await client.query('rollback').catch(()=>{});throw Error(`Remote snapshot failed (${error.code||'unknown'}).`);}finally{await client.end().catch(()=>{});}
