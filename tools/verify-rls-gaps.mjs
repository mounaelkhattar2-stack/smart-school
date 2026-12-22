import fs from 'node:fs';
import { Client } from 'pg';

const env = Object.fromEntries(fs.readFileSync('.env', 'utf8').split(/\r?\n/).filter(x => x.trim() && !x.trim().startsWith('#')).map(l => { const i = l.indexOf('='); return [l.slice(0, i).trim(), l.slice(i + 1).trim()]; }));
const c = new Client({ connectionString: env.DATABASE_URL, ssl: { rejectUnauthorized: false } });
await c.connect();

const noPolicy = (await c.query(`
  select c.relname from pg_class c join pg_namespace n on n.oid=c.relnamespace
  where n.nspname='public' and c.relkind='r' and c.relrowsecurity
  and not exists (select 1 from pg_policies p where p.schemaname='public' and p.tablename=c.relname)
  order by 1`)).rows.map(r => r.relname);
console.log('RLS enabled but no policies:', noPolicy.join(', '));

// grants on those tables
const grants = (await c.query(`
  select table_name, grantee, privilege_type from information_schema.role_table_grants
  where table_schema='public' and table_name = any($1) and grantee in ('anon','authenticated','service_role')
  order by table_name, grantee, privilege_type`, [noPolicy])).rows;
for (const g of grants) console.log(`  grant: ${g.table_name} -> ${g.grantee}: ${g.privilege_type}`);
await c.end();
