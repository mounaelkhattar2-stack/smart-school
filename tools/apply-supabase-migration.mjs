import fs from 'node:fs';
import path from 'node:path';
import pg from 'pg';

const env = Object.fromEntries(fs.readFileSync('.env','utf8').split(/\r?\n/).filter(x => x.trim() && !x.trim().startsWith('#')).map(line => {
  const i = line.indexOf('=');
  return i < 0 ? ['', ''] : [line.slice(0,i).trim(), line.slice(i+1).trim().replace(/^['"]|['"]$/g,'')];
}));
const projectRef = 'dnkaxkxncgnrgijrmstx';
const host = new URL(env.DATABASE_URL).hostname;
if (new URL(env.SUPABASE_URL).hostname.split('.')[0] !== projectRef || /^(localhost|127\.|::1)/i.test(host)) throw Error('Configured Supabase URL does not match the verified project or database URL is local.');
const file = path.resolve(process.argv[2] || '');
if (!file.startsWith(path.resolve('supabase/migrations') + path.sep)) throw Error('Migration must be inside supabase/migrations.');
const match = path.basename(file).match(/^(\d{14})_(.+)\.sql$/);
if (!match) throw Error('Migration filename must contain a 14-digit version and name.');
const sql = fs.readFileSync(file,'utf8');
function hasTopLevelTransactionControl(source) {
  let i=0, quote=null, dollar=null;
  while (i<source.length) {
    if (dollar) { const end=source.indexOf(dollar,i); if (end<0) return false; i=end+dollar.length; dollar=null; continue; }
    if (quote) { if (source[i]==='\\' && quote==="'") { i+=2; continue; } if (source[i]===quote) { if (source[i+1]===quote) { i+=2; continue; } quote=null; } i++; continue; }
    if (source.startsWith('--',i)) { const end=source.indexOf('\n',i+2); i=end<0?source.length:end+1; continue; }
    if (source.startsWith('/*',i)) { const end=source.indexOf('*/',i+2); i=end<0?source.length:end+2; continue; }
    if (source[i]==="'" || source[i]==='"') { quote=source[i++]; continue; }
    if (source[i]==='$') { const m=source.slice(i).match(/^\$[A-Za-z_][A-Za-z0-9_]*\$|^\$\$/); if (m) { dollar=m[0]; i+=dollar.length; continue; } }
    const m=source.slice(i).match(/^(BEGIN|COMMIT|ROLLBACK)\b/i); if (m) return true;
    i++;
  }
  return false;
}
if (hasTopLevelTransactionControl(sql)) throw Error('Migration must not contain BEGIN, COMMIT, or ROLLBACK; this runner owns the transaction.');
const client = new pg.Client({connectionString:env.DATABASE_URL,ssl:{ca:fs.readFileSync(env.SUPABASE_DB_CA_CERT,'utf8'),rejectUnauthorized:true},connectionTimeoutMillis:15000});
try {
  await client.connect();
  await client.query('begin');
  await client.query("set local lock_timeout='5s'");
  await client.query("set local statement_timeout='30s'");
  const prior=await client.query('select 1 from supabase_migrations.schema_migrations where version=\$1',[match[1]]);
  if (prior.rowCount) throw Error('Migration version already exists.');
  await client.query(sql);
  await client.query('insert into supabase_migrations.schema_migrations(version,name,statements) values(\$1,\$2,\$3)',[match[1],match[2],[sql]]);
  await client.query('commit');
  console.log('PASS: additive migration ' + match[1] + ' applied and recorded transactionally to ' + projectRef + '.');
} catch (error) {
  await client.query('rollback').catch(() => {});
  console.error('Migration was not applied (' + (error.code || error.message) + ').');
  process.exitCode=1;
} finally { await client.end().catch(() => {}); }
