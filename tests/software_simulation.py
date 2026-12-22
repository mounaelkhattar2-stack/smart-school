"""Host-side behavior simulations and source contract checks for SMART SCHOOL.

These tests execute Python mock models. They do not execute the ESP32 C++ or
simulate physical AS608, RTC, LCD, LEDs, buttons, Wi-Fi, or buzzer drivers.
"""
from pathlib import Path
import unittest
from datetime import date

ROOT = Path(__file__).resolve().parents[1]
FW = ROOT / "SMART_CLASS_TCSF1"


class MockFingerprint:
    def __init__(self, occupied=()):
        self.slots = set(occupied)
        self.captures = []

    def enroll(self, template_id, capture_results=("ok",) * 2, model_results=("ok",), count_results=("ok",)):
        if template_id not in (1, 2):
            return "bad_id"
        if template_id in self.slots:
            return "occupied"
        if len(capture_results) < 2:
            return "capture_timeout"
        initial_count = len(self.slots)
        for capture in capture_results[:2]:
            self.captures.append(capture)
            if capture != "ok": return capture
        if model_results[0] != "ok": return model_results[0]
        self.slots.add(template_id)
        if count_results[0] != "ok" or len(self.slots) != initial_count + 1:
            return "count_verification_failed"
        return "ok"

    @staticmethod
    def search(reply):
        return reply


def template_slot_occupied(bitmap, template_id):
    return bool(bitmap[(template_id % 256) // 8] & (1 << (template_id % 8)))


def index_response_valid(ack, index_bytes, received_checksum):
    if ack != 0 or len(index_bytes) != 32:
        return False
    expected = (0x07 + 0x23 + ack + sum(index_bytes)) & 0xFFFF
    return expected == received_checksum


class MockBackend:
    def __init__(self):
        self.events = {}

    @staticmethod
    def resolve(template_id):
        if template_id == 1: return "MOCK-MARZAK"
        if template_id == 2: return "MOCK-YASSER"
        return None

    def attend(self, template_id, occurrence, event_id):
        student = self.resolve(template_id)
        if not student: return "rejected_unknown"
        key = (student, occurrence)
        if key in self.events or event_id in self.events.values(): return "duplicate"
        self.events[key] = event_id
        return "simulated_confirmed"


class DeleteConfirmation:
    def __init__(self): self.armed = None
    def command(self, text):
        if text in (f"DELETE {i}" for i in range(1, 5)):
            self.armed = int(text.split()[1]); return "armed"
        if text in (f"CONFIRM DELETE {i}" for i in range(1, 5)):
            target = int(text.rsplit(" ", 1)[1])
            if self.armed == target:
                self.armed = None; return "deleted"
        self.armed = None
        return "ignored"


class ButtonDebounce:
    def __init__(self, interval=35): self.interval=interval; self.stable=True; self.last=True; self.changed=0
    def sample(self, value, now):
        if value!=self.last: self.last=value; self.changed=now
        if value!=self.stable and now-self.changed>=self.interval:
            self.stable=value
            return value is False
        return False


class MockWifiReconnect:
    def __init__(self, configured): self.configured=configured; self.next_attempt=0; self.attempts=0
    def begin(self, now):
        if self.configured: self.next_attempt=now+10000
    def update(self, now, connected=False):
        if self.configured and not connected and now>=self.next_attempt:
            self.attempts+=1
            self.next_attempt=now+15000


class MockBuzzer:
    patterns={
        "success":[(1,130),(0,240),(1,130),(0,1)],
        "duplicate":[(1,130),(0,1)],
        "pending":[(1,130),(0,190),(1,130),(0,190),(1,130),(0,1)],
        "unauthorized":[(1,620),(0,1)],
        "previous_absence":[(0,500),(1,320),(0,240),(1,320),(0,1)],
        "enrollment":[(1,80),(0,70),(1,160),(0,80)],
        "error":[(1,520),(0,250),(1,520),(0,250),(1,520),(0,1)],
    }
    def __init__(self, enabled): self.enabled=enabled; self.gpio=[]; self.events=[]
    def play(self, name):
        self.events.append(name)
        if self.enabled: self.gpio.extend(self.patterns[name])


def simulate_event(event, buzzer, previous_absent=False):
    if event == "registration_success":
        buzzer.play("enrollment")
        return "registered"
    if event == "attendance_success":
        result = "recorded"
        buzzer.play("success")
        if previous_absent:
            buzzer.play("previous_absence")
        return result
    if event == "duplicate_attendance":
        buzzer.play("duplicate")
        return "duplicate"
    if event == "unknown_fingerprint":
        buzzer.play("unauthorized")
        return "unknown"
    buzzer.play("error")
    return "error"


def simulate_attendance(backend, template_id, occurrence, event_id, previous_status, buzzer):
    result = backend.attend(template_id, occurrence, event_id)
    if result == "simulated_confirmed":
        buzzer.play("success")
        if previous_status == "absent": buzzer.play("previous_absence")
        return "recorded"
    if result == "duplicate":
        buzzer.play("duplicate")
        return result
    if result == "pending":
        buzzer.play("pending")
        return result
    if result == "rejected_unknown":
        buzzer.play("unauthorized")
        return result
    buzzer.play("error")
    return "error"


class MockSchedule:
    lessons = [("FRANCAIS", 480, 630), ("MATHEMATIQUES", 630, 720),
               ("PHYSIQUE", 840, 930), ("ARABE", 930, 1020)]
    @classmethod
    def current_or_next(cls, minute):
        return next(((i, lesson) for i, lesson in enumerate(cls.lessons)
                     if lesson[2] > minute), None)


class ContractSimulations(unittest.TestCase):
    def test_sensor_module_is_independent_and_uses_progress_callback(self):
        h = (FW / "fingerprint_manager.h").read_text()
        cpp = (FW / "fingerprint_manager.cpp").read_text()
        self.assertNotIn("DisplayManager", h + cpp)
        self.assertIn("FingerprintProgressCallback", h)
        self.assertIn("FINGER_UART_NUM", h)
        self.assertIn("FINGER_BAUD_PRIMARY", cpp)

    def test_each_student_uses_one_verified_template_from_two_captures(self):
        sensor = MockFingerprint()
        self.assertEqual(sensor.enroll(1), "ok")
        self.assertEqual(len(sensor.captures), 2)
        self.assertEqual(sensor.slots, {1})
        second = MockFingerprint()
        self.assertEqual(second.enroll(2), "ok")
        self.assertEqual(second.slots, {2})
        source = (FW / "fingerprint_manager.cpp").read_text()
        self.assertEqual(source.count("waitForImage(FINGER_WAIT_MS)"), 2)
        self.assertEqual(source.count("storeModel(slot)"), 1)
        self.assertIn('loadModel(slot);logCode("verify stored template"', source)
        self.assertIn('getTemplateCount();logCode("verify stored template count"', source)
        self.assertIn("initialCount+1", source)
        self.assertIn("templateSlotOccupied(slot,occupied)", source)

    def test_sensor_failure_and_occupied_slots_do_not_overwrite(self):
        failed = MockFingerprint()
        self.assertEqual(failed.enroll(1, ("ok", "communication")), "communication")
        self.assertEqual(failed.slots, set())
        occupied = MockFingerprint({1})
        self.assertEqual(occupied.enroll(1), "occupied")
        self.assertEqual(occupied.slots, {1})
        mismatch = MockFingerprint()
        self.assertEqual(mismatch.enroll(2, ("ok", "ok"), ("mismatch",)), "mismatch")
        self.assertEqual(mismatch.slots, set())
        bad_count = MockFingerprint()
        self.assertEqual(bad_count.enroll(1, count_results=("sensor_error",)), "count_verification_failed")
        self.assertEqual(bad_count.slots, {1})  # stored but unverified; retained without false success
        enroll_source = (FW / "fingerprint_manager.cpp").read_text().split("bool FingerprintManager::enrollStudent", 1)[1].split("uint8_t FingerprintManager::deleteTemplate", 1)[0]
        self.assertNotIn("deleteModel", enroll_source)  # failed enrollment never auto-erases a template

    def test_index_bitmap_reads_exact_slots_and_fails_closed(self):
        bitmap = bytearray(32)
        bitmap[0] = 0b00010010  # slots 1 and 4
        self.assertTrue(template_slot_occupied(bitmap, 1))
        self.assertFalse(template_slot_occupied(bitmap, 2))
        self.assertTrue(template_slot_occupied(bitmap, 4))
        source = (FW / "fingerprint_manager.cpp").read_text()
        self.assertIn("uint8_t command[]={0x1F,page}", source)
        self.assertIn("response.length!=35", source)
        self.assertIn("checksum!=received", source)
        self.assertIn("if(!templateSlotOccupied(slot,occupied)||!occupied)return FingerprintEnrollmentResult::VERIFICATION_FAILED;", source)
        page = bytearray(32)
        page[0] = 0b00000010
        checksum = (0x07 + 0x23 + sum([0] + list(page))) & 0xFFFF
        self.assertTrue(index_response_valid(0, page, checksum))
        self.assertFalse(index_response_valid(0, page, checksum ^ 1))
        self.assertFalse(index_response_valid(1, page, checksum))
        self.assertFalse(index_response_valid(0, page[:-1], checksum))

    def test_fingerprint_recognition_success_no_match_and_communication_failure(self):
        self.assertEqual(MockFingerprint.search(2), 2)
        self.assertEqual(MockFingerprint.search("no_match"), "no_match")
        self.assertEqual(MockFingerprint.search("communication_error"), "communication_error")

    def test_two_people_have_distinct_test_slot_mappings(self):
        b = MockBackend()
        self.assertEqual(b.resolve(1), "MOCK-MARZAK")
        self.assertEqual(b.resolve(2), "MOCK-YASSER")
        self.assertNotEqual(b.resolve(1), b.resolve(2))
        self.assertIsNone(b.resolve(5))

    def test_attendance_per_occurrence_dedup_and_unknown_reject(self):
        b = MockBackend()
        self.assertEqual(b.attend(1, 2026121401, "ev-a"), "simulated_confirmed")
        self.assertEqual(b.attend(1, 2026121401, "ev-b"), "duplicate")
        self.assertEqual(b.attend(2, 2026121401, "ev-c"), "simulated_confirmed")
        self.assertEqual(b.attend(5, 2026121401, "ev-d"), "rejected_unknown")
        self.assertIn("!strcmp(eventIds_[i],event)", (FW / "backend_manager.cpp").read_text())
        models=(FW/"models.h").read_text()
        self.assertIn("CONFIRMED, DUPLICATE, PENDING, REVIEW_REQUIRED, REJECTED, UNAVAILABLE",models)
        ino=(FW/"SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn('return "CONFIRMED"',ino)
        self.assertIn('return "DUPLICATE"',ino)
        self.assertIn('Attendance result=%s; pending=%u; mode=%s',ino)

    def test_mock_attendance_is_not_persistent_and_new_day_is_new_occurrence(self):
        b = MockBackend()
        self.assertEqual(b.attend(1, 2026121401, "ev-a"), "simulated_confirmed")
        self.assertEqual(b.attend(1, 2026121501, "ev-b"), "simulated_confirmed")
        reboot = MockBackend()
        self.assertEqual(reboot.events, {})
        self.assertIn("Mock timetable and RAM-only records are not school data", (FW / "README.md").read_text())

    def test_example_schedule_current_upcoming_and_gaps(self):
        self.assertEqual(MockSchedule.current_or_next(480)[0], 0)
        self.assertEqual(MockSchedule.current_or_next(660)[0], 1)
        self.assertEqual(MockSchedule.current_or_next(750)[0], 2)
        self.assertEqual(MockSchedule.current_or_next(630)[0], 1)  # exact lesson boundary
        self.assertIsNone(MockSchedule.current_or_next(1020))

    def test_deletion_requires_matching_two_step_confirmation(self):
        d = DeleteConfirmation()
        self.assertEqual(d.command("CONFIRM DELETE 1"), "ignored")
        self.assertEqual(d.command("DELETE 1"), "armed")
        self.assertEqual(d.command("CONFIRM DELETE 2"), "ignored")
        self.assertEqual(d.command("DELETE 3"), "armed")
        self.assertEqual(d.command("CONFIRM DELETE 3"), "deleted")
        src = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn('"CONFIRM DELETE %u %c"', src)
        active_source = "".join(p.read_text() for p in FW.iterdir() if p.suffix in (".cpp", ".h", ".ino"))
        self.assertNotIn("emptyDatabase(", active_source)
        self.assertNotIn("deleteModel(0xffff", active_source)

    def test_reserved_button_has_no_attendance_reset_action(self):
        cfg = (FW / "config.h").read_text()
        hw = (FW / "hardware.cpp").read_text()
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn("RESERVED_BUTTON_PIN 33", cfg)
        self.assertNotIn("takeResetPress", hw + ino)
        self.assertNotIn("resetToday", ino)

    def test_both_button_inputs_debounce_at_configured_interval(self):
        b = ButtonDebounce()
        self.assertFalse(b.sample(False, 1))
        self.assertTrue(b.sample(False, 36))
        self.assertFalse(b.sample(False, 100))
        self.assertFalse(b.sample(True, 110))
        self.assertFalse(b.sample(True, 145))
        hw=(FW / "hardware.cpp").read_text()
        self.assertIn("reserved_.update()", hw)

    def test_every_documented_serial_command_has_a_controller_branch(self):
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        for command in ("HELP", "STATUS", "ENROLL ", "ME", "YASSER", "CANCEL", "SCHEDULE", "DELETE %u", "CONFIRM DELETE"):
            self.assertIn(command, ino)
        self.assertIn("selectMockEnrollment", ino)

    def test_ui_feedback_is_not_lost_and_sensor_scan_errors_reach_lcd(self):
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn("static void handleCommand(const char *cmd){\n  lastEventAt=millis();", ino)
        self.assertIn("static void beginEnrollment(){\n  lastEventAt=millis();", ino)
        self.assertIn('"VERIFIEZ LIAISON"', ino)
        self.assertIn("lastSensorErrorUiAt>=2000", ino)

    def test_button_debounce_and_buzzer_modes(self):
        hw = (FW / "hardware.cpp").read_text()
        self.assertIn("BUTTON_DEBOUNCE_MS", hw)
        disabled = hw.split("#else", 1)[1].split("#endif", 1)[0]
        self.assertIn("pinMode(BUZZER_PIN, INPUT)", disabled)
        self.assertNotIn("digitalWrite(BUZZER_PIN", disabled)
        for pattern in ("SUCCESS", "DUPLICATE", "UNAUTHORIZED", "PREVIOUS_ABSENCE", "ENROLLMENT", "ERROR"):
            self.assertIn(f"BuzzerPattern::{pattern}", hw)
        self.assertIn("BuzzerPattern::PENDING", hw)
        active=MockBuzzer(True)
        for name in active.patterns: active.play(name)
        self.assertEqual(len(active.gpio), 29)
        self.assertEqual(len({tuple(p) for p in active.patterns.values()}), 7)
        disabled=MockBuzzer(False)
        for name in disabled.patterns: disabled.play(name)
        self.assertEqual(disabled.gpio, [])

    def test_buzzer_calls_are_connected_to_required_event_handlers(self):
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        enroll = ino.split("static void beginEnrollment(){", 1)[1].split("static void handleCommand", 1)[0]
        attend = ino.split("static void attendanceAction(", 1)[1].split("static void beginEnrollment", 1)[0]
        self.assertIn("hardware.buzzerEnrollmentSuccess()", enroll)
        self.assertIn("hardware.buzzerSuccess()", attend)
        self.assertIn("hardware.buzzerDuplicate()", attend)
        self.assertIn("hardware.buzzerUnauthorized()", attend)
        self.assertIn("hardware.buzzerError()", attend)
        self.assertIn("hardware.buzzerPreviousAbsence()", attend)
        self.assertIn("hardware.setLeds(true,false)", enroll)
        self.assertIn("finishFeedback(false)", attend)
        self.assertIn("case AttendanceResult::REVIEW_REQUIRED", attend)
        self.assertIn("reply.accessReview", attend)
        self.assertIn("hardware.buzzerPreviousAbsence()", attend)
        self.assertLess(attend.index("AttendanceReply reply=attendance.record"), attend.index("switch(reply.result)"))
        review = attend.split("if(reply.result==AttendanceResult::CONFIRMED&&reply.accessReview)", 1)[1]
        self.assertNotIn("buzzerUnauthorized", review)
        self.assertIn("hardware.updateBuzzer()", ino)
        hw = (FW / "hardware.cpp").read_text()
        self.assertIn("queuedBuzzerPattern_=BuzzerPattern::PREVIOUS_ABSENCE", hw)
        self.assertIn("const BuzzerPattern next=queuedBuzzerPattern_", hw)
        buzzer_service = hw.split("void Hardware::startBuzzer", 1)[1].split("void Hardware::setLeds", 1)[0]
        self.assertNotIn("delay(", buzzer_service)
        self.assertIn("BUZZER_DRIVER_INSTALLED 1", (FW / "config.h").read_text())

    def test_six_buzzer_events_are_distinct_and_absence_keeps_current_attendance(self):
        b = MockBuzzer(True)
        self.assertEqual(simulate_event("registration_success", b), "registered")
        self.assertEqual(b.events[-1], "enrollment")
        self.assertEqual(simulate_event("attendance_success", b, previous_absent=True), "recorded")
        self.assertEqual(b.events[-2:], ["success", "previous_absence"])
        self.assertEqual(simulate_event("duplicate_attendance", b), "duplicate")
        self.assertEqual(b.events[-1], "duplicate")
        self.assertEqual(simulate_event("unknown_fingerprint", b), "unknown")
        self.assertEqual(b.events[-1], "unauthorized")
        self.assertEqual(simulate_event("hardware_backend_error", b), "error")
        self.assertEqual(b.events[-1], "error")
        source = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertLess(source.index("AttendanceReply reply=attendance.record"),
                        source.index("if(reply.result==AttendanceResult::CONFIRMED&&reply.accessReview)"))
        self.assertIn("case AttendanceResult::REVIEW_REQUIRED", source)

    def test_attendance_sound_counts_and_durations_match_acceptance_semantics(self):
        b=MockBuzzer(True)
        self.assertEqual(simulate_event("attendance_success",b),"recorded")
        self.assertEqual([d for on,d in b.gpio if on],[130,130])
        b.gpio.clear();simulate_event("duplicate_attendance",b)
        self.assertEqual([d for on,d in b.gpio if on],[130])
        b.gpio.clear();b.play("pending")
        self.assertEqual([d for on,d in b.gpio if on],[130,130,130])
        b.gpio.clear();simulate_event("unknown_fingerprint",b)
        self.assertEqual([d for on,d in b.gpio if on],[620])
        b.gpio.clear();simulate_event("hardware_backend_error",b)
        self.assertEqual([d for on,d in b.gpio if on],[520,520,520])
        source=(FW/"hardware.cpp").read_text()
        self.assertIn("successMs[] = {130, 240, 130, 1}",source)
        self.assertIn("duplicateMs[] = {130, 1}",source)
        self.assertIn("pendingMs[] = {130, 190, 130, 190, 130, 1}",source)
        self.assertIn("unauthorizedMs[] = {620, 1}",source)
        self.assertIn("errorMs[] = {520, 250, 520, 250, 520, 1}",source)
        b.gpio.clear();simulate_event("attendance_success",b,previous_absent=True)
        self.assertEqual(b.gpio[:4],[(1,130),(0,240),(1,130),(0,1)])
        self.assertEqual(b.gpio[4:],[(0,500),(1,320),(0,240),(1,320),(0,1)])

    def test_yasser_prior_absence_still_records_now_and_duplicate_stays_distinct(self):
        backend = MockBackend()
        buzzer = MockBuzzer(True)
        self.assertEqual(simulate_attendance(backend, 1, 2026121501, "marzak-now", "present", buzzer), "recorded")
        self.assertIn(("MOCK-MARZAK", 2026121501), backend.events)
        self.assertEqual(buzzer.events, ["success"])
        buzzer.events.clear()
        self.assertEqual(simulate_attendance(backend, 2, 2026121601, "y-now", "absent", buzzer), "recorded")
        self.assertIn(("MOCK-YASSER", 2026121601), backend.events)
        self.assertEqual(buzzer.events, ["success", "previous_absence"])
        buzzer.events.clear()
        self.assertEqual(simulate_attendance(backend, 2, 2026121601, "y-retry", "absent", buzzer), "duplicate")
        self.assertEqual(buzzer.events, ["duplicate"])

    def test_mock_previous_session_present_and_absent_scenarios_are_separate(self):
        backend=MockBackend();buzzer=MockBuzzer(True)
        self.assertEqual(simulate_attendance(backend,1,2026121501,"me-present","present",buzzer),"recorded")
        self.assertEqual(buzzer.events,["success"])
        self.assertIn(("MOCK-MARZAK",2026121501),backend.events)
        buzzer.events.clear()
        self.assertEqual(simulate_attendance(backend,2,2026121501,"y-absent","absent",buzzer),"recorded")
        self.assertEqual(buzzer.events,["success","previous_absence"])
        self.assertIn(("MOCK-YASSER",2026121501),backend.events)

    def test_wifi_reconnect_intervals_and_mock_backend_boundary(self):
        wifi = MockWifiReconnect(True)
        wifi.begin(0)
        wifi.update(9999)
        self.assertEqual(wifi.attempts, 0)
        wifi.update(10000)
        self.assertEqual(wifi.attempts, 1)
        wifi.update(24999)
        self.assertEqual(wifi.attempts, 1)
        wifi.update(25000)
        self.assertEqual(wifi.attempts, 2)
        off = MockWifiReconnect(False)
        off.begin(0)
        off.update(999999)
        self.assertEqual(off.attempts, 0)
        source = (FW / "network_manager.cpp").read_text()
        self.assertIn("nextAttemptAt_=millis()+10000", source)
        self.assertIn("nextAttemptAt_=millis()+15000", source)
        self.assertIn("WiFi.mode(WIFI_OFF)", source)
        backend = (FW / "backend_manager.cpp").read_text()
        self.assertIn("(void)networkAvailable", backend)
        self.assertIn("BACKEND_MODE_MOCK", backend)
        self.assertIn('Wi-Fi connected; ESP32 station MAC=%s IP=%s RSSI=%ld dBm', source)
        self.assertLess(source.index('WiFi.status()==WL_CONNECTED'),source.index('WiFi.macAddress()'))
        self.assertNotIn('Serial.printf("Wi-Fi password', source)
        self.assertIn("/SMART_CLASS_TCSF1/secrets.h", (ROOT / ".gitignore").read_text())
        self.assertTrue((FW / "secrets.example.h").exists())
        self.assertIn('#include "secrets.h"', (FW / "config.h").read_text())
        self.assertIn('BACKEND_MODE_MOCK 0', (FW / "config.h").read_text())
        self.assertIn('SMART_DEVICE_CONFIGURED 0', (FW / "config.h").read_text())

    def test_lcd_scrolls_long_text_and_handles_french_accents(self):
        dm = (FW / "display_manager.cpp").read_text()
        self.assertIn("offsets_[r]", dm)
        self.assertIn("LCD_COLUMNS", dm)
        self.assertIn("Convert UTF-8 French accents", dm)
        self.assertIn("if(!strcmp(text_[row],value))return", dm)

    def test_lcd_idle_format_leaves_column_zero_blank_and_scrolls_after_column_one(self):
        dm = (FW / "display_manager.cpp").read_text()
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn("out[0]=' '", dm)
        self.assertIn("lcd_->setCursor(0,row)", dm)  # column 0 is explicitly written blank
        self.assertIn("out[i+1]", dm)                # scrolled characters begin at column 1
        self.assertIn("n>LCD_COLUMNS-1", dm)
        self.assertIn('"%s %02u/%02u %02u:%02u"', ino)
        self.assertIn('"%s %02uh%02u"', ino)
        # Dec 15, 2026 is Tuesday. A full row uses 15 printable columns after the blank.
        row1 = f"Mar {15:02d}/{12:02d} {21:02d}:{31:02d}"
        row2 = "FRANCAIS 10h30"
        self.assertEqual(date(2026, 12, 15).weekday(), 1)  # Tuesday (Monday is 0)
        self.assertLessEqual(len(row1), 15)
        self.assertLessEqual(len(row2), 15)

    def test_rtc_setclock_is_explicit_and_normal_restart_preserves_time(self):
        rtc = (FW / "rtc_manager.cpp").read_text()
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn("rtc_.lostPower()", rtc)
        self.assertIn("const DateTime buildLocalTime(F(__DATE__), F(__TIME__))", rtc)
        self.assertIn("rtc_.adjust(buildLocalTime)", rtc)
        setup = ino.split("void setup(){", 1)[1].split("void loop(){", 1)[0]
        self.assertIn("rtc.begin()", setup)
        self.assertNotIn("rtc.synchronizeFromBuildTime", setup)
        self.assertIn('!strcmp(cmd,"SETCLOCK")', ino)
        self.assertIn("rtc.synchronizeFromBuildTime()", ino)

    def test_lcd_rtc_share_explicit_i2c_initialization_and_french_clock_error(self):
        dm = (FW / "display_manager.cpp").read_text()
        rtc = (FW / "rtc_manager.cpp").read_text()
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn("Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN)", dm)
        self.assertIn("display.begin();rtc.begin()", ino)
        self.assertIn('"HORLOGE A REGLER"', ino)
        self.assertIn('"ERREUR HORLOGE"', ino)
        self.assertIn('"VERIFIEZ DS3231"', ino)
        self.assertIn('"HEURE LOCALE PC"', ino)

    def test_required_user_visible_messages_are_french(self):
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        for message in ("INSCRIPTION", "POSEZ VOTRE DOIGT", "RETIREZ LE DOIGT",
                        "REPOSEZ LE DOIGT", "INSCRIPTION OK", "PRESENCE VALIDEE",
                        "VOIR DIRECTION", "Entrez", "EMPREINTE",
                        "DEJA ENREGISTRE", "SERVEUR INDISPONIBLE", "AUCUN COURS PREVU",
                        "HORLOGE A REGLER", "MODE TEST HORS LIGNE"):
            self.assertIn(message, ino + (FW / "backend_manager.cpp").read_text())
        display = (FW / "display_manager.cpp").read_text()
        self.assertIn("lcdChar", display)
        self.assertIn("%s %02u/%02u %02u:%02u", ino)

    def test_website_authority_and_no_secrets_in_firmware(self):
        readme = (FW / "README.md").read_text()
        api = (ROOT / "docs/SMART_SCHOOL_DEVICE_API.md").read_text()
        self.assertIn("device-attendance", readme)
        self.assertIn("device-attendance", api)
        self.assertNotIn("/rest/v1/rpc/device_submit_fingerprint_attendance", api)
        self.assertIn("BACKEND_MODE_MOCK=1", readme)
        self.assertNotIn("service_role", "".join(p.read_text(errors="ignore") for p in FW.glob("*.*")))

    def test_authenticated_device_edge_path_is_scoped_and_idempotent(self):
        migration=(ROOT/"supabase/migrations/20261216000100_fingerprint_device_attendance.sql").read_text()
        proposal=(ROOT/"supabase/proposals/device_attendance_edge.sql").read_text()
        base=(ROOT/"supabase/migrations/20261112000100_school_schema.sql").read_text()
        backend=(FW/"backend_manager.cpp").read_text()
        edge=(ROOT/"supabase/functions/device-attendance/index.ts").read_text()
        self.assertIn("auth_user_id uuid unique references auth.users(id)",migration)
        self.assertIn("security invoker",migration)
        self.assertIn("auth_user_id=(select auth.uid())",migration)
        self.assertIn("revoke execute on function public.device_submit_fingerprint_attendance(text,smallint,uuid) from public,anon,authenticated",proposal)
        self.assertIn("service_submit_device_attendance",proposal)
        self.assertIn("grant execute on function public.service_submit_device_attendance(uuid,text,smallint,uuid,timestamptz,uuid) to service_role",proposal)
        self.assertIn("grant execute on function public.service_get_device_time(uuid,text) to service_role",proposal)
        self.assertIn("unique(occurrence_id,student_id)",base)
        self.assertIn("on conflict(occurrence_id,student_id) do nothing",proposal)
        self.assertIn("event_key := p_device_id||':'||p_event_id::text",proposal)
        self.assertIn("Africa/Casablanca",proposal)
        self.assertIn("/auth/v1/token?grant_type=password",backend)
        self.assertIn('"/functions/v1/"+functionName',backend)
        self.assertIn('postAuthenticatedFunction("device-attendance"',backend)
        self.assertIn("service_submit_device_attendance",edge)
        self.assertIn("service_get_device_time",edge)
        self.assertIn("caller.auth.getUser",edge)
        self.assertIn("durably_recorded",proposal)
        self.assertIn("permanent_error",proposal)
        rollback=(ROOT/"supabase/proposals/device_attendance_edge.rollback.sql").read_text()
        self.assertIn("app.smart_school_rollback_device_id",rollback)
        self.assertNotIn("where auth_user_id is not null",rollback)
        self.assertNotIn("service_role",backend)
        self.assertIn("BACKEND=UNCONFIGURED",backend)
        self.assertIn("SERVEUR INDISPONIBLE",backend)

    def test_direction_dashboard_and_attendance_views_refresh_from_realtime(self):
        app=(ROOT/"public/app.js").read_text()
        self.assertIn("channel('direction-attendance-live')",app)
        self.assertIn("table:'attendance'",app)
        self.assertIn("if(state.view==='dashboard')renderDashboard()",app)
        self.assertIn("else if(state.view==='absences'){loadAbsenceRows();loadAttendanceWorkflows();}",app)

    def test_local_nvs_contains_only_durable_queue_and_mapping_version(self):
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        am = (FW / "attendance_manager.cpp").read_text()
        bm = (FW / "backend_manager.cpp").read_text()
        queue = (FW / "attendance_queue.cpp").read_text() + (FW / "attendance_queue.h").read_text()
        self.assertNotIn("Preferences", am)
        self.assertNotIn("putBool", am)
        self.assertIn("Preferences", queue + bm)
        self.assertIn("queue_.enqueue", bm)
        self.assertIn("queue_.acknowledge", bm)
        self.assertIn("queue_.quarantine", bm)
        self.assertIn("bool recover(const char *eventId)", queue)
        self.assertIn("state_.items[i].status=PENDING", queue)
        self.assertIn("return {AttendanceResult::PENDING", bm)
        self.assertIn("PreviousLessonStatus::UNKNOWN", bm)
        self.assertIn("occurrenceKeys_", bm)
        self.assertIn("reply.result==AttendanceResult::CONFIRMED&&reply.accessReview", ino)
        self.assertIn('!strcmp(previous,"ABSENT")?PreviousLessonStatus::ABSENT', bm)

    def test_identity_slots_and_previous_absence_do_not_reject_current_attendance(self):
        bm = (FW / "backend_manager.cpp").read_text()
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn('if(!strcmp(s,"ME"))enrollment_={true,1,"MOCK-MARZAK","Marzak"}', bm)
        self.assertIn('else if(!strcmp(s,"YASSER"))enrollment_={true,2,"MOCK-YASSER","Yasser"}', bm)
        self.assertIn('if(id==1){out={1,"MOCK-MARZAK","Marzak",true};return true;}', bm)
        self.assertIn('if(id==2){out={2,"MOCK-YASSER","Yasser",true};return true;}', bm)
        self.assertIn('out={static_cast<uint8_t>(id),"SERVER-RESOLVED","",false}', bm)
        confirmed = ino.index("case AttendanceResult::CONFIRMED")
        warning = ino.index("if(reply.result==AttendanceResult::CONFIRMED&&reply.accessReview)")
        self.assertLess(confirmed, warning)
        self.assertIn("hardware.setLeds(true,true)", ino)
        warning_block = ino[warning:ino.index("\n}", warning)]
        self.assertNotIn("AttendanceResult::REJECTED", warning_block)
        self.assertNotIn("buzzerUnauthorized", warning_block)

    def test_unrecognized_sensor_ack_is_distinguished_from_no_match(self):
        src = (FW / "fingerprint_manager.cpp").read_text()
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        self.assertIn('case FINGERPRINT_NOTFOUND:return "NO_MATCH"', src)
        self.assertIn('default:return "UNRECOGNIZED_MODULE_STATUS"', src)
        self.assertIn('status=%u/0x%02X', src)
        self.assertIn('code==FINGERPRINT_NOTFOUND', ino)
        self.assertIn('hardware.setLeds(false,true)', ino)

    def test_sixth_template_refusal_contract(self):
        ino = (FW / "SMART_CLASS_TCSF1.ino").read_text()
        bm = (FW / "backend_manager.cpp").read_text()
        bh = (FW / "backend_manager.h").read_text()
        fm = (FW / "fingerprint_manager.cpp").read_text()
        edge = (ROOT / "supabase/functions/fingerprint-enrollment/index.ts").read_text()
        app = (ROOT / "public/app.js").read_text()
        self.assertIn("MAX_TEMPLATES_REFUSED", bh)
        self.assertIn("MAX_TEMPLATES_REACHED", bm)
        self.assertIn("templateCount>=maxTemplates", bm)
        self.assertIn("MAX_TEMPLATES_REACHED", fm)
        self.assertIn('MAX TEMPLATES %u/%u', ino)
        self.assertIn("AUCUN 6E GABARIT", ino)
        self.assertIn("MAX_TEMPLATES_REACHED", edge)
        self.assertIn("Aucun sixième gabarit ne peut être enrôlé.", app)


if __name__ == "__main__":
    unittest.main(verbosity=2)
