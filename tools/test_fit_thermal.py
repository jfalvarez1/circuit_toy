import io
import math
import unittest

from fit_thermal import fit, read_samples


class ThermalFitTests(unittest.TestCase):
    def test_irregular_sample_spacing(self):
        samples = [(t+8, 20 + 15*(1-math.exp(-t/10))) for t in (0, .5, 1, 4, 9, 16, 21, 32)]
        model = fit(samples, step_w=.15)
        self.assertAlmostEqual(model.tau, 10, places=5)
        self.assertAlmostEqual(model.rth, 100, places=5)
        self.assertAlmostEqual(model.cth, .1, places=6)
        self.assertLess(model.rms, 1e-6)

    def test_noisy_cooling(self):
        samples = [(t, 29 + 25*math.exp(-t/22) + .05*math.sin(t)) for t in range(80)]
        model = fit(samples, rth=200)
        self.assertAlmostEqual(model.cth, .11, delta=.001)
        self.assertAlmostEqual(model.rise, -25, delta=.02)
        self.assertLess(model.rms, .04)
        self.assertAlmostEqual(fit(samples, step_w=-.125).rth, 200, delta=.2)
        with self.assertRaises(ValueError):
            fit(samples, step_w=.125)

    def test_calibrated_voltage(self):
        for offset in (.7, -.02):
            with self.subTest(offset=offset):
                csv = "time_s,sensor_v\n" + "".join(
                    f"{t},{offset - .002 * 12 * (1 - math.exp(-t/5))}\n" for t in range(25))
                model = fit(read_samples(io.StringIO(csv), -.002), step_w=.1)
                self.assertAlmostEqual(model.tau, 5, places=5)
                self.assertAlmostEqual(model.rth, 120, places=5)
                with self.assertRaises(ValueError):
                    fit(read_samples(io.StringIO(csv), .002), step_w=.1)

    def test_require_explicit_calibration(self):
        for slope in (None, 0, math.inf, math.nan):
            with self.subTest(slope=slope), self.assertRaises(ValueError):
                read_samples(io.StringIO("time_s,sensor_v\n0,0.68\n"), slope)
        with self.assertRaises(ValueError):
            read_samples(io.StringIO("time_s,junction_c\n0,25\n"), -.002)

    def test_reject_inadequate_records(self):
        data = [(i, 20 + 40*(1-math.exp(-i/8))) for i in range(40)]
        for samples in [data[:1], data[:10], data[::5], data[::-1], data[:10] + data[9:],
                        [(i, 20) for i in range(40)], data + [(40, math.nan)],
                        [(i, 25 + math.sin(i)) for i in range(40)]]:
            with self.subTest(samples=samples), self.assertRaises(ValueError):
                fit(samples, step_w=.4)
        for options in [{}, {"step_w": 0}, {"rth": -1}, {"rth": 100, "step_w": .4}]:
            with self.subTest(options=options), self.assertRaises(ValueError):
                fit(data, **options)


if __name__ == "__main__":
    unittest.main()
