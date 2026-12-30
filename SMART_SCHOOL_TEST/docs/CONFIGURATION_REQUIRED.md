# Configuration required

## Public examples and private local values

`config/.env.example`, `website/.env.example`, `firmware/.../secrets.example.h`, and `config/fingerprint-mappings.example.json` are placeholder/example files intended for source control. They contain no live project keys or real identity-to-slot assignments.

Keep the real local mapping in `config/fingerprint-mappings.json`; it is ignored by Git and was preserved. The seed script reads that file, not the fictional example. Keep private Supabase service credentials, role passwords, device password and browser build configuration in ignored local `.env` files or the existing local `secrets.h`. Never put a service-role key into the website config or firmware source.

## Exact seed project restriction

The seed script accepts only project ref `exqhvfcgdiboilmnptvc` and URL `https://exqhvfcgdiboilmnptvc.supabase.co`. It validates the ref and URL independently, checks HTTPS and rejects URL credentials, ports, paths, query strings and fragments. Production and every other project are rejected. `SMART_SCHOOL_TEST_MODE=true` and `SMART_SCHOOL_TEST_SEED_CONFIRM=I_UNDERSTAND_TEST_ONLY` remain required.

Create the separate Supabase project, apply the isolated migration chain through an authorized process, and configure only its own Edge Function secrets. The seed script is not run as part of this work. It refuses a non-empty target and attempts compensating cleanup if an insert fails; because Auth and REST writes cannot share one transaction, inspect the TEST project if it reports incomplete rollback.

The public mapping example is fictional. For local TEST operation, the existing private mapping manifest is used to seed two students, one class, three human profiles, one machine-only device identity, the TEST device registration, pilot rows and mapping rows. Parent attaches to only the first student. Existing RLS uses that one parent `student_id`; the Parent cannot see the other student. Teacher and Director access both through their existing roles.
