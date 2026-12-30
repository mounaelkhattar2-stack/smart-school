# TEST accounts

The guarded seed mechanism provisions exactly one Director, one Teacher and one Parent human profile. It also provisions one machine-only Auth identity for the TEST device; that identity has no school profile and is not a dashboard user. Passwords and the service key come from ignored local environment configuration only.

The Parent is attached only to the first student in the private local mapping manifest. The existing RLS model uses one `profiles.student_id` for parent authorization. The Parent cannot view the second student; Teacher and Director retain their class/role access.
