# Architecture

The TEST website reuses the existing role-aware static frontend. Without a configured, matching TEST Supabase URL/project reference and publishable key, it fails closed. The schema and RLS model assign the Parent to only the first student in the private local seed manifest; the Parent cannot access the other student. The Teacher's active lesson assigns the single class, and Director keeps the existing Direction role access.

The seed creates three human role profiles plus one machine-only device Auth identity. It loads identity names and sensor slot assignments from the private, Git-ignored local mapping manifest. Public firmware/source/docs use only fictional mapping examples.

The TEST device backend reads server mappings for the existing AS608 templates. The local manifest and seed are configured separately from the production database. The firmware enrollment flag remains disabled. No physical sensor contents are accessed by this project setup.
