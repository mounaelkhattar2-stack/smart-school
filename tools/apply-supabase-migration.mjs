import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import pg from 'pg';

const env = Object.fromEntries(fs.readFileSync('.env','utf8').split(/\r?\n/).filter(x => x.trim() && !x.trim().startsWith('#')).map(line => {
  const i = line.indexOf('=');
  return i < 0 ? ['', ''] : [line.slice(0,i).trim(), line.slice(i+1).trim().replace(/^['"]|['"]$/g,'')];
}));
const projectRef = 'dnkaxkxncgnrgijrmstx';
if (!env.SUPABASE_URL || !env.DATABASE_URL || !env.SUPABASE_DB_CA_CERT) throw Error('SUPABASE_URL, DATABASE_URL, and SUPABASE_DB_CA_CERT are required in .env.');
const supabaseUrl = new URL(env.SUPABASE_URL);
const databaseUrl = new URL(env.DATABASE_URL);
const databaseUser = decodeURIComponent(databaseUrl.username);
const directHost = databaseUrl.hostname === `db.${projectRef}.supabase.co`;
const poolerHost = databaseUrl.hostname.endsWith('.pooler.supabase.com') && databaseUser.split('.').at(-1) === projectRef;
if (supabaseUrl.hostname !== `${projectRef}.supabase.co` || (!directHost && !poolerHost)) throw Error('Configured Supabase URL and database connection do not both match the verified project.');
const args = process.argv.slice(2);
const dryRun = args.includes('--dry-run');
const migrationArgument = args.find(arg => arg !== '--dry-run');
if (!migrationArgument || args.filter(arg => arg !== '--dry-run').length !== 1) throw Error('Provide one versioned migration path and optional --dry-run.');
const migrationsRoot = fs.realpathSync(path.resolve('supabase/migrations'));
const file = fs.realpathSync(path.resolve(migrationArgument));
const relativeFile = path.relative(migrationsRoot, file);
if (relativeFile === '..' || relativeFile.startsWith(`..${path.sep}`) || path.isAbsolute(relativeFile)) throw Error('Migration must be inside supabase/migrations.');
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
const hash = crypto.createHash('sha256').update(sql).digest('hex').toUpperCase();
if (dryRun) {
  console.log(`PASS: dry-run migration ${match[1]} targets ${projectRef} through ${databaseUrl.hostname}; SHA256 ${hash}; no database connection opened.`);
  process.exit(0);
}
const client = new pg.Client({connectionString:env.DATABASE_URL,ssl:{ca:fs.readFileSync(env.SUPABASE_DB_CA_CERT,'utf8'),rejectUnauthorized:true},connectionTimeoutMillis:15000});
try {
  await client.connect();
  await client.query('begin');
  await client.query("set local lock_timeout='5s'");
  await client.query("set local statement_timeout='30s'");
  const prior=await client.query('select 1 from supabase_migrations.schema_migrations where version=\$1',[match[1]]);
  if (prior.rowCount) throw Error('Migration version already exists.');
  const latest=await client.query('select max(version) as version from supabase_migrations.schema_migrations');
  if (latest.rows[0]?.version && match[1] <= latest.rows[0].version) throw Error('Migration version must be newer than the hosted migration history.');
  await client.query(sql);
  await client.query('insert into supabase_migrations.schema_migrations(version,name,statements) values(\$1,\$2,\$3)',[match[1],match[2],[sql]]);
  await client.query('commit');
  console.log('PASS: additive migration ' + match[1] + ' applied and recorded transactionally to ' + projectRef + '.');
} catch (error) {
  await client.query('rollback').catch(() => {});
  console.error('Migration was not applied (' + (error.code || error.message) + ').');
  process.exitCode=1;
} finally { await client.end().catch(() => {}); }
