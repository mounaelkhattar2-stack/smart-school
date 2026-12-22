"""Host model of queue storage transitions. This does not execute ESP32 code."""
import copy
import unittest


class QueueModel:
    def __init__(self, disk=None, capacity=2):
        self.disk = disk if disk is not None else {"active": {}, "archive": {}}
        self.capacity = capacity

    def enqueue(self, key, data):
        active = self.disk["active"]
        if key in active:
            return active[key] == (data, "pending")
        if key in self.disk["archive"] or len(active) >= self.capacity:
            return False
        active[key] = (data, "pending")
        return True

    def quarantine(self, key):
        data, _ = self.disk["active"][key]
        self.disk["active"][key] = (data, "quarantined")

    def archive(self, key, interrupt=False):
        active, archive = self.disk["active"], self.disk["archive"]
        if key not in active or active[key][1] != "quarantined":
            return False
        if key in archive:
            if archive[key] != active[key]:
                return False
        elif len(archive) >= self.capacity:
            return False
        archive[key] = copy.deepcopy(active[key])
        if interrupt:
            return False
        del active[key]
        return True

    def restore(self, key, interrupt=False):
        active, archive = self.disk["active"], self.disk["archive"]
        if key not in archive:
            return False
        data, _ = archive[key]
        if key not in active and len(active) >= self.capacity:
            return False
        if key in active and active[key][0] != data:
            return False
        active[key] = (data, "pending")
        if interrupt:
            return False
        del archive[key]
        return True


class QueueRecoveryTests(unittest.TestCase):
    def test_duplicate_and_overflow(self):
        q = QueueModel()
        self.assertTrue(q.enqueue("a", (1, 10)))
        self.assertTrue(q.enqueue("a", (1, 10)))
        self.assertFalse(q.enqueue("a", (2, 10)))
        self.assertTrue(q.enqueue("b", (2, 11)))
        self.assertFalse(q.enqueue("c", (3, 12)))

    def test_archive_frees_slots_without_losing_records(self):
        q = QueueModel()
        q.enqueue("a", (1, 10))
        q.enqueue("b", (2, 11))
        q.quarantine("a")
        self.assertTrue(q.archive("a"))
        self.assertTrue(q.enqueue("c", (3, 12)))
        self.assertFalse(q.restore("a"))
        del q.disk["active"]["c"]  # simulate a durable acknowledgement
        self.assertTrue(q.restore("a"))
        self.assertEqual(q.disk["active"]["a"], ((1, 10), "pending"))

    def test_reboot_between_archive_and_release(self):
        q = QueueModel()
        q.enqueue("a", (1, 10))
        q.quarantine("a")
        self.assertFalse(q.archive("a", interrupt=True))
        q = QueueModel(copy.deepcopy(q.disk))
        self.assertTrue(q.archive("a"))
        self.assertFalse(q.restore("missing"))
        self.assertFalse(q.restore("a", interrupt=True))
        q = QueueModel(copy.deepcopy(q.disk))
        self.assertTrue(q.restore("a"))
        self.assertEqual(q.disk["active"]["a"], ((1, 10), "pending"))

    def test_archive_full_retains_active(self):
        q = QueueModel()
        for key in ("a", "b"):
            q.enqueue(key, (key, 10))
            q.quarantine(key)
            self.assertTrue(q.archive(key))
        q.enqueue("c", (3, 12))
        q.quarantine("c")
        self.assertFalse(q.archive("c"))
        self.assertIn("c", q.disk["active"])

    def test_quarantined_and_archived_ids_cannot_be_enqueued_again(self):
        q = QueueModel()
        q.enqueue("a", (1, 10))
        q.quarantine("a")
        self.assertFalse(q.enqueue("a", (1, 10)))
        self.assertTrue(q.archive("a"))
        self.assertFalse(q.enqueue("a", (1, 10)))
        self.assertEqual(q.disk["archive"]["a"], ((1, 10), "quarantined"))

    def test_conflicting_active_record_prevents_restore(self):
        q = QueueModel()
        q.enqueue("a", (1, 10))
        q.quarantine("a")
        q.archive("a")
        q.disk["active"]["a"] = ((2, 11), "pending")
        self.assertFalse(q.restore("a"))
        self.assertEqual(q.disk["archive"]["a"], ((1, 10), "quarantined"))
        self.assertEqual(q.disk["active"]["a"], ((2, 11), "pending"))


if __name__ == "__main__":
    unittest.main()
