# Production vs TEST

`SMART_SCHOOL_TEST` has a distinct website, firmware, Supabase config, migration chain and seed workflow. The seed is restricted to TEST project ref `exqhvfcgdiboilmnptvc` and the exact matching HTTPS URL; all other project refs and URLs are rejected. No production project URL or credential is configured.

Real identity-to-slot data stays in the local ignored `config/fingerprint-mappings.json`. The public `config/fingerprint-mappings.example.json` has fictional identities and sample slot numbers only. Firmware source and public documentation use the example identities, not the local identity-to-slot associations. No biometric bytes are stored in the manifest or backend mapping rows.

The Parent profile attaches only to the first student in the local manifest. Existing RLS checks that profile student ID. The Teacher is assigned to the class with both students, and Director retains the existing role permissions.
