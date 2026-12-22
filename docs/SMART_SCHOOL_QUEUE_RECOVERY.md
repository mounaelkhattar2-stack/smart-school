# Local queue recovery

The serial console runs at 115200 baud. Use it only with an authorized operator and a private terminal session. Queue records may contain sensitive identifiers. Avoid shared terminal logs.

## Inspect and recover

1. Enter `STATUS` for pending and quarantined counts.
2. Enter `QUEUE LIST` to list quarantined and archived event UUIDs.
3. For an active quarantined event, investigate the rejection before using `RECOVER <event_uuid>` followed by `CONFIRM RECOVER <event_uuid>` within 15 seconds. This returns the original event to pending.
4. To free an active slot while retaining the event, enter `QUEUE ARCHIVE <event_uuid>`. The archive is written and read back before the active slot is released.
5. To retry an archived event, enter `QUEUE RESTORE <event_uuid>`. A free active slot is required. The original event data is retained.

The active queue and archive each have 32 slots. The archive uses additional device storage. If storage is full or unavailable, the operation is refused and the original record is retained. A power interruption can leave a copy in both locations. Repeat the archive or restore operation after checking the listing.

## Retain a record externally

1. Enter `QUEUE EXPORT <event_uuid>` for an archived event.
2. Save the complete exported record to an approved private location and verify the saved copy.
3. Enter `QUEUE RELEASE <event_uuid>`, then `CONFIRM RELEASE <event_uuid>` within 15 seconds. Release removes the on-device archive copy. It requires an export in the current session.

Never release a record without verifying the external copy. If the archive is full and no approved storage location is available, retain the records and stop accepting additional scans when the active queue is full.

## Startup problems

An unrecognized or damaged queue format blocks attendance and leaves the original stored bytes untouched. Preserve the device and arrange a separately approved data recovery procedure. Do not erase flash or reset storage to clear the error.
