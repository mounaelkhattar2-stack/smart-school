# TEST fingerprint mapping seed

The seed script reads the private local mapping at `config/fingerprint-mappings.json`. The file is ignored by Git and intentionally retained for local TEST use. It is not printed by the seed script.

`config/fingerprint-mappings.example.json` is fictional example data. Its student IDs, display names and sample slots do not represent physical sensor assignments. Do not copy those examples to an AS608.

The script is restricted to the exact approved TEST Supabase ref and URL, requires explicit confirmation, and never accepts another project. It creates independent TEST mapping rows only when manually run by an authorized operator. Partial failures trigger best-effort reverse-order cleanup; if cleanup is incomplete, inspect the TEST project before retrying.
