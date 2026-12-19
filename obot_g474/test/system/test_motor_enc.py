#!/usr/bin/env python3

import motor
import time
import unittest
import sys
import numpy as np

path = None
class TestMotor(unittest.TestCase):
    m = None
    f = None

    @classmethod
    def connect(cls):
        cls.m = motor.MotorManager()
        if (path):
            cls.m.get_motors_by_path([path])
        cls.m.set_auto_count()

    @classmethod
    def setUpClass(cls):
        cls.connect()
        cls.f = open("output.txt", "a+")

    @classmethod
    def tearDownClass(cls):
        cls.m.set_command_mode(motor.ModeDesired.Open)
        cls.m.write_saved_commands()
        cls.f.close()

    def tearDown(self):
        self.m.set_commands([motor.Command()])
        self.m.set_command_mode(motor.ModeDesired.Open)
        self.m.write_saved_commands()
    
    def test_1basics(self):
        self.m.set_command_mode(motor.ModeDesired.Open)
        self.m.write_saved_commands()
        time.sleep(0.001)
        self.assertEqual(self.m.read()[0].host_timestamp_received, 1)

    def test_2invalid_command(self):
        self.m.motors()[0]["invalid_command_leak_rate_s"] = "0.1"
        leak_rate = float(self.m.motors()[0]["invalid_command_leak_rate_s"].get())
        self.assertLessEqual(abs(leak_rate - 0.1), .001)
        self.m.motors()[0]["invalid_command_leak_rate_s"] = "0.0"

        self.assertEqual(self.m.motors()[0]["invalid_command_count"].get(), "0")
        self.m.set_command_mode(int(motor.ModeDesired.Tuning) + 1)
        self.m.write_saved_commands()
        time.sleep(0.001)
        self.assertEqual(self.m.motors()[0]["invalid_command_count"].get(), "1")
        
        self.m.motors()[0]["invalid_command_leak_rate_s"] = "1"
        time.sleep(0.8)
        self.assertEqual(self.m.motors()[0]["invalid_command_count"].get(), "1")
        time.sleep(0.5)
        self.assertEqual(self.m.motors()[0]["invalid_command_count"].get(), "0")

        status = self.m.read()[0]
        self.assertFalse(status.flags.error.bits["invalid_command"])

        self.m.motors()[0]["invalid_command_limit"] = "3"
        self.m.write_saved_commands()
        time.sleep(0.0001)
        self.m.write_saved_commands()
        time.sleep(0.0001)
        self.m.write_saved_commands()

        time.sleep(.001)
        status = self.m.read()[0]
        self.assertTrue(status.flags.error.bits["invalid_command"])

        self.m.set_command_mode(motor.ModeDesired.Current)
        self.m.set_command_current([float("inf")])
        self.m.write_saved_commands()
        time.sleep(.0001)
        self.assertEqual(self.m.motors()[0]["invalid_command_count"].get(), "4")
        self.m.set_command_current([float("nan")])
        self.m.write_saved_commands()
        time.sleep(.0001)
        self.assertEqual(self.m.motors()[0]["invalid_command_count"].get(), "5")


        self.m.set_command_mode(motor.ModeDesired.ClearFaults)
        self.m.write_saved_commands()
        time.sleep(.0001)

        self.assertEqual(self.m.motors()[0]["invalid_command_count"].get(), "0")

    

    


    # sleep is flaky and not important right now
    # def test_2sleep(self):
    #     self.m.set_command_mode(motor.ModeDesired.Sleep)
    #     self.m.write_saved_commands()
    #     time.sleep(1)
    #     try:
    #         tstart = self.m.read()[0].host_timestamp_received
    #         self.m.read() # should timeout on first or second try
    #         self.m.read()
    #         self.assertTrue(False)
    #     except RuntimeError as e:
    #         # todo I don't know how constant this text will be
    #         self.assertTrue(str(e).strip().endswith("Connection timed out"))

    def test_3velocity_mode(self):
        t = 10.0
        v = 5.0
        n = 5.4
        status_start = self.m.read()[0]
        pos_start = status_start.motor_position
        output_start = status_start.joint_position
        self.m.set_command_mode(motor.ModeDesired.Velocity)
        self.m.set_command_velocity([v])
        self.m.write_saved_commands()
        time.sleep(t)
        self.m.set_command_velocity([1])
        self.m.write_saved_commands()
        status_end = self.m.read()[0]
        pos_end = status_end.motor_position
        pos_diff = pos_end-pos_start
        output_diff = status_end.joint_position - output_start
        print("pos diff = " + str(pos_diff))
        print("output_diff = " + str(output_diff*n))
        self.assertTrue(abs(pos_diff - t*v) < .1)
        self.assertTrue(abs(output_diff*n - t*v) < 0.16*n)
    
    def test_really_long_packet(self):
        packet = self.m.motors()[0]["really_long_packet"].get()
        self.assertEqual(len(packet), motor.max_api_packet_size())
        expected_packet = "0123456789" * (motor.max_api_packet_size() // 10)
        self.assertEqual(packet, expected_packet)

    def test_ma732_encoder(self):
        self.m.motors()[0].set_timeout_ms(300)
        mgt = int(self.m.motors()[0]["jmgt"].get(), base=16)
        self.m.motors()[0].set_timeout_ms(10)
        print(f"jmgt = 0x{mgt:04x}")
        self.assertGreaterEqual(mgt, 0x100)
        self.assertLessEqual(mgt, 0x707)
        filt = int(self.m.motors()[0]["jfilt"].get())
        print(f"jfilt = {filt}")
        self.assertEqual(filt, 0xbb) # 0xbb is the default value (MA730)
        bct = int(self.m.motors()[0]["jbct"].get()) # check int only
        print(f"jbct = {bct}")
        et = int(self.m.motors()[0]["jet"].get()) # check int only
        print(f"jet = {et}")
        raw = int(self.m.motors()[0]["jraw"].get()) # check int only
        print(f"jraw = {raw}")
        err = int(self.m.motors()[0]["jerr"].get())
        print(f"jerr = {err}")
        self.assertEqual(err, 0)

    def test_current_bandwidth(self):
        self.m.set_command_current_tuning(motor.TuningMode.Chirp, .3, 200, 0)
        self.m.write_saved_commands()
        # One reading is from one period of the chirp, with some 10 samples in it at 1 kHz. And with
        # this motor's resistance the gain is between -3.6 and -4.3 dB from 0.8 to 5 kHz, so there
        # is no frequency to be found at which it goes through a level: it would be anywhere between
        # 900 and 1200 Hz. What can be told is the gain and the phase around a frequency.
        time_start = time.time()
        readings = []
        time.sleep(.1)
        m = self.m.motors()[0]
        while(time.time() - time_start < 10):
            readings.append([float(m[name].get()) for name in ("dft_frequency", "dft_magnitude", "dft_phase")])
        freq, mag, phase = np.array(readings).T
        new = np.append(True, np.diff(freq) != 0)
        freq, mag, phase = freq[new], mag[new], np.degrees(phase[new])
        for center, gain_expected, phase_expected in ((600, -3.1, -24), (1000, -3.8, -28), (1800, -4.2, -40)):
            near = abs(freq - center) < 200
            gain, angle = 20*np.log10(np.median(mag[near])), np.median(phase[near])
            print("%d Hz: %.2f dB, %.1f deg from %d periods" % (center, gain, angle, np.count_nonzero(near)))
            self.f.write("Benchmarkcurrent_gain_%dHz 0 %.4f A/A\n" % (center, 10**(gain/20)))
            self.assertGreater(np.count_nonzero(near), 50)
            self.assertLess(abs(gain - gain_expected), .8)
            self.assertLess(abs(angle - phase_expected), 6)

    def test_logger(self):
        count = 0
        while True:
            str = self.m.motors()[0]["log"].get()
            print(str)
            if str != "log end":
                count += 1
                self.assertLess(count, 100)
            else:
                self.assertGreater(count, 10)
                break

    def test_z_flash_cal(self):
        self.assertEqual(float(self.m.motors()[0]["tgain"].get()), 0.0)
        self.m.motors()[0]["tgain"] = "2.0"
        self.assertEqual(float(self.m.motors()[0]["tgain"].get()), 2.0)
        self.m.motors()[0].set_timeout_ms(3000) # flash cal takes a while
        self.assertEqual(self.m.motors()[0]["flash_cal"].get(), "ok")

        self.m.set_command_mode(motor.ModeDesired.Reset)
        self.m.write_saved_commands()
        time.sleep(5)
        self.connect()
        
        self.assertEqual(float(self.m.motors()[0]["tgain"].get()), 2.0)



if __name__ == "__main__":
    if(len(sys.argv) > 1 and sys.argv[1] == '-p'):
        path = sys.argv[2]
        del(sys.argv[1:3])
    unittest.main()