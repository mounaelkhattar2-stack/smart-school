# TEST ESP32 firmware configuration

The separate sketch uses a TEST-only device ID and server-authoritative fingerprint mappings. The real local identity-to-slot association is read by the guarded seed process from the private, Git-ignored mapping manifest. It is not copied into firmware source. The public firmware mock path uses fictional sample student identities and example slots only.

The device identity is machine-only and has no school profile. Keep its email/password, Wi-Fi credentials, Supabase URL/key and TLS material in a local ignored `secrets.h` created from `secrets.example.h`. The build remains fail-closed without those settings. Firmware enrollment is disabled by default; do not enable it for the existing templates.

The actual local mapping file is retained for TEST operation. It stores identity-to-slot metadata only, not fingerprint bytes. No physical sensor inspection, template change, enrollment or upload was done. Public docs do not disclose the real slot assignment.
