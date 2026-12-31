import com.lychee0829.easyeffects.ApoImporter;

/** JVM test for the pure-Java Equalizer APO / GraphicEQ importer (run with json jar on the classpath). */
public class ApoImporterTest {
    private static int checks = 0;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) throw new AssertionError("FAILED: " + what);
    }

    private static void eq(float a, float b) {
        check(Math.abs(a - b) < 1e-4f, a + " == " + b);
    }

    public static void main(String[] args) {
        // Parametric APO with Channel: R
        String apo = "Preamp: -3 dB\n"
                + "Filter 1: ON PK Fc 100 Hz Gain 4 dB Q 1.2\n"
                + "Filter 2: ON PK Fc 1000 Hz Gain -2 dB Q 2.0\n"
                + "Filter 3: ON HP Fc 30 Hz Q 0.7\n"
                + "Channel: R\n"
                + "Filter 4: ON PK Fc 3000 Hz Gain 3 dB Q 1.5\n";
        ApoImporter.Result r = ApoImporter.parse("eq_apo.txt", apo);
        check(r.success, "parse ok");
        eq(r.preamp, -3f);
        eq(r.preampRight, -3f);
        check(r.splitChannels, "split channels when Channel: R used");
        check(r.left.size() == 3 && r.right.size() == 1, "left=3 right=1");
        eq(r.left.get(0).frequency, 100f);
        eq(r.left.get(1).frequency, 1000f);
        eq(r.left.get(2).frequency, 30f);
        check("Hi-pass".equals(r.left.get(2).typeLabel), "HP -> Hi-pass");
        eq(r.right.get(0).frequency, 3000f);
        eq(r.right.get(0).gain, 3f);
        check("Bell".equals(r.right.get(0).typeLabel), "PK -> Bell");

        // GraphicEQ points
        ApoImporter.Result g = ApoImporter.parse("eq_graphic.txt",
                "GraphicEQ: 32 0; 64 2; 125 4; 250 2; 500 0; 1000 -2; 2000 0; 4000 3; 8000 1; 16000 0");
        check(g.success && g.left.size() == 10, "GraphicEQ 10 bands");
        eq(g.left.get(0).frequency, 32f);
        eq(g.left.get(9).frequency, 16000f);
        eq(g.left.get(1).gain, 2f);
        eq(g.left.get(0).q, 4.36f);
        check("Bell".equals(g.left.get(0).typeLabel), "GraphicEQ -> Bell");

        // Include: with a resolver
        ApoImporter.Result inc = ApoImporter.parse("main.txt",
                "Include: sub.txt\nFilter 1: ON PK Fc 500 Hz Gain 2 dB Q 1.0\n",
                name -> "sub.txt".equals(name) ? "Filter 2: ON HP Fc 80 Hz Q 0.7\n" : null);
        check(inc.success, "include parse ok");
        check(inc.warnings.isEmpty(), "no include warnings");
        check(inc.left.size() == 2, "include bands prepended: 2");
        eq(inc.left.get(0).frequency, 80f);
        eq(inc.left.get(1).frequency, 500f);

        // Channel switching
        ApoImporter.Result ch = ApoImporter.parse("ch.txt",
                "Filter 1: ON PK Fc 100 Hz Gain 1 dB Q 1\n"
                        + "Channel: L\nFilter 2: ON PK Fc 200 Hz Gain 2 dB Q 1\n"
                        + "Channel: R\nFilter 3: ON PK Fc 300 Hz Gain 3 dB Q 1\n");
        check(ch.splitChannels, "channel split");
        check(ch.left.size() == 2 && ch.right.size() == 1, "ch L=2 R=1");
        eq(ch.left.get(0).frequency, 100f);
        eq(ch.left.get(1).frequency, 200f);
        eq(ch.right.get(0).frequency, 300f);

        System.out.println("checks=" + checks + " failures=0");
        if (checks < 20) throw new AssertionError("too few checks");
        System.out.println("All ApoImporter tests passed.");
    }
}
