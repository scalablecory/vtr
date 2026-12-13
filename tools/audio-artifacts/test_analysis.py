import unittest
import numpy as np
from scipy.signal.windows import tukey
from analysis import harmonic_metrics, reconstructed_peak, spectrum, summary, converged_peak, sinc_peak_reference, period_closure


class AnalyzerCalibration(unittest.TestCase):
    def test_coherent_amplitude_dc_harmonics(self):
        n = np.arange(16384)
        x = .3 + .4 * np.sin(2 * np.pi * 79 * n / len(n))
        x += .004 * np.sin(2 * np.pi * 158 * n / len(n))
        a = spectrum(x)
        self.assertAlmostEqual(a[0], .3, places=13)
        self.assertAlmostEqual(a[79], .4, places=13)
        self.assertAlmostEqual(a[158], .004, places=13)
        m = harmonic_metrics(x, [79])
        self.assertAlmostEqual(m["resolved_product_ratio"], .01, places=12)
        self.assertLess(m["resolved_folded_ratio"], 1e-12)

    def test_folded_family_and_collisions(self):
        n = np.arange(16384)
        k = 6001
        folded = abs(3 * k - len(n))
        x = .4 * np.sin(2 * np.pi * k * n / len(n)) + .004 * np.sin(2 * np.pi * folded * n / len(n))
        m = harmonic_metrics(x, [k])
        self.assertAlmostEqual(m["resolved_folded_ratio"], .01, places=11)
        self.assertEqual(m["collision_bins"], 0)
        self.assertGreater(harmonic_metrics(np.sin(2*np.pi*1024*n/len(n)), [1024])["collision_bins"], 0)

    def test_noncoherent_window_gain(self):
        n = np.arange(16384)
        x = .6 * np.sin(2 * np.pi * 701.13 * n / len(n))
        a = spectrum(x, coherent=False)
        self.assertLess(abs(a[701] - .6), .01)
        self.assertLess(a[650], 1e-6)

    def test_hard_clipping_is_detected(self):
        n = np.arange(16384)
        x = np.clip(np.sin(2 * np.pi * 79 * n / len(n)), -.5, .5)
        m = harmonic_metrics(x, [79])
        self.assertGreater(m["resolved_product_ratio"], .15)

    def test_reconstruction_finds_intersample_peak_and_converges(self):
        n = np.arange(8192)
        x = np.sin(2 * np.pi * .25 * n + np.pi / 4)
        # Taper endpoints so the calibration does not measure zero-extension overshoot.
        x *= tukey(len(n), .5)
        self.assertLess(np.max(np.abs(x)), .708)
        p8 = reconstructed_peak(x, 8, 64)
        p16 = reconstructed_peak(x, 16, 96)
        p32 = reconstructed_peak(x, 32, 128)
        self.assertLess(abs(p32 - 1), 2e-5)
        self.assertLess(abs(p16-p32), 2e-5)
        self.assertLess(abs(p8-p32), 3e-5)

    def test_summary_uses_the_quantized_input(self):
        x = np.array([.1, -.1, 1.25, -1.25], dtype=np.float32)
        m = summary(x)
        self.assertEqual(m["sample_peak"], 1.25)
        self.assertEqual(m["dc"], 0.)
        self.assertEqual(m["over_unity_samples"], 2)
        self.assertAlmostEqual(m["rms"], float(np.sqrt(np.mean(x.astype(np.longdouble)**2))), places=15)

    def test_independent_fourier_peak_convergence(self):
        n = np.arange(4096)
        x = np.sin(2*np.pi*.25*n+np.pi/4)*tukey(len(n), .5)
        # Qualify the production grid budget; independently require the known
        # analytic peak to be accurate to 2e-6 below.
        result = converged_peak(x)
        self.assertTrue(result["converged"])
        self.assertLess(abs(result["peak"]-1), 2e-6)
        self.assertLessEqual(result["time_grid_error_bound"],1e-4+1e-4*result["peak"])

    def test_direct_sinc_refines_known_half_sample_peak(self):
        n=np.arange(4096)
        x=np.sin(2*np.pi*.25*n+np.pi/4)*tukey(len(n),.5)
        result=sinc_peak_reference(x,1600.49,.05)
        self.assertTrue(result["success"])
        self.assertLess(abs(result["peak"]-1),2e-6)
        self.assertLess(abs(result["at_frame"]-1600.5),2e-5)

    def test_period_closure_distinguishes_multitone_asymmetry_startup_and_source_floor(self):
        n=np.arange(1024)
        cycle=.2+.02*np.sin(2*np.pi*n/len(n))
        self.assertGreater(abs(np.mean(cycle[:512])-np.mean(cycle[512:])),.001)
        y=np.tile(cycle,4);x=np.full_like(y,.2)
        result=period_closure(x,y,3072,1024,3,2e-6,2e-7)
        self.assertTrue(result["locally_closed"])
        startup=y.copy();startup[:1024]*=.5
        self.assertFalse(period_closure(x,startup,3072,1024,3,2e-6,2e-7)["locally_closed"])
        changed=x.copy();changed[0]+=.001
        self.assertFalse(period_closure(changed,y,3072,1024,3,2e-6,2e-7)["locally_closed"])

    def test_invalid_measurements_fail(self):
        for x in [[], [float("nan")]*4, [float("inf")]*4]:
            with self.assertRaises(ValueError):
                spectrum(x)
            with self.assertRaises(ValueError):
                summary(x)


if __name__ == "__main__":
    unittest.main()
