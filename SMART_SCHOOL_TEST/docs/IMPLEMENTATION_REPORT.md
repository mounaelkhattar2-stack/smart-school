# Implementation report

- The folder has a separate role-based website, Supabase migration/function tree, seed mechanism and ESP32 project.
- The real local identity-to-slot mapping file is preserved and ignored by Git. A fictional mapping example is provided for publication. Firmware source and documentation no longer encode the real student-to-slot associations.
- The seed script accepts only ref `exqhvfcgdiboilmnptvc` and its exact matching HTTPS URL, checked independently. It still requires test mode and explicit confirmation, refuses non-empty tables, and now attempts reverse-order compensating cleanup after partial failure. It was not executed.
- `.gitignore` excludes the private mapping, `firmware/BUILD.log`, generated firmware build outputs, website `dist/`, `.env` files, and secret headers while retaining examples.

No files were staged, committed or pushed. No seed, SQL, test, build, deploy, database or hardware action was performed for this publication-preparation task.
