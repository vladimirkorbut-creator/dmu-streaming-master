// The first five are tone references: 8-band balance (dB, mean removed) of five DMU masters, measured by this plugin's own analyser.
constexpr int kNumStyles = 21;
constexpr Style kStyles[kNumStyles] = {
    // name          45     90    180   360    900   2200   5000   11000    dens  warm  width ratio atk rel
    {"Liquid DnB", {6.60f, 6.28f, 3.21f, 1.34f, -0.50f, -3.44f, -5.83f, -7.66f}, 0.45f, 0.30f, 1.12f, 2.5f, 18, 140},
    {"Dark Trap",  {7.87f, 7.00f, 3.73f, 0.54f, -1.05f, -2.71f, -5.90f, -9.48f}, 0.40f, 0.45f, 1.00f, 2.5f, 28, 180},
    {"Fusion Hop", {3.64f, 7.32f, 5.79f, 2.12f, -0.35f, -3.74f, -6.57f, -8.21f}, 0.50f, 0.50f, 1.00f, 2.5f, 25, 200},
    {"Dub / Ska",  {6.70f, 7.27f, 4.62f, 1.47f, -0.91f, -3.05f, -5.73f, -10.38f}, 0.45f, 0.50f, 1.08f, 2.2f, 30, 220},
    {"Pop",        {5.16f, 6.14f, 4.16f, 2.94f, 0.30f, -2.51f, -6.11f, -10.09f}, 0.45f, 0.30f, 1.06f, 2.2f, 22, 160},
    // Genres: the average DMU master with the genre's own tilt, compression, warmth and width.
    {"Drum n Bass", {6.79f, 7.40f, 3.50f, 0.48f, -1.30f, -2.89f, -5.63f, -9.36f}, 0.55f, 0.20f, 1.06f, 3.0f, 30, 100},
    {"Dubstep", {7.59f, 7.60f, 3.10f, 1.28f, -0.50f, -3.49f, -6.83f, -8.96f}, 0.55f, 0.20f, 1.04f, 2.5f, 30, 140},
    {"Electronic", {5.69f, 7.70f, 5.70f, 2.68f, 0.20f, -2.99f, -6.03f, -8.66f}, 0.35f, 0.20f, 1.08f, 2.0f, 25, 150},
    {"Techno", {4.79f, 6.50f, 4.30f, 2.08f, -1.50f, -2.69f, -6.73f, -8.76f}, 0.40f, 0.15f, 1.00f, 2.0f, 25, 120},
    {"Bass House", {7.49f, 8.30f, 3.40f, 1.38f, -0.70f, -3.69f, -7.23f, -9.46f}, 0.60f, 0.20f, 1.00f, 2.5f, 32, 100},
    {"Trap", {5.79f, 7.60f, 5.50f, 1.98f, -1.30f, -2.89f, -5.73f, -7.96f}, 0.50f, 0.30f, 1.10f, 2.4f, 40, 150},
    {"Modern Hip Hop", {5.69f, 7.20f, 4.70f, 2.48f, -0.50f, -3.59f, -7.03f, -8.46f}, 0.50f, 0.25f, 1.00f, 2.0f, 45, 100},
    {"Trip Hop", {5.99f, 7.00f, 4.30f, 0.98f, -1.30f, -3.79f, -7.53f, -9.86f}, 0.35f, 0.60f, 1.04f, 2.0f, 30, 200},
    {"Modern Pop", {5.79f, 6.90f, 4.30f, 1.98f, -0.10f, -2.69f, -5.83f, -8.26f}, 0.45f, 0.15f, 1.16f, 2.4f, 24, 100},
    {"R&B", {5.39f, 7.60f, 5.30f, 2.28f, 0.20f, -2.19f, -5.63f, -9.76f}, 0.50f, 0.30f, 1.00f, 2.4f, 12, 90},
    {"Rock", {5.59f, 6.20f, 3.30f, 2.28f, -1.50f, -2.69f, -5.53f, -8.66f}, 0.40f, 0.40f, 1.02f, 2.2f, 25, 150},
    {"Vocal Ballad", {5.79f, 6.80f, 4.50f, 1.88f, -0.20f, -3.39f, -6.63f, -8.66f}, 0.30f, 0.35f, 1.16f, 1.8f, 30, 220},
    // Universal: small fixed moves on top of the song's own tone, nothing is matched.
    {"Warm", {0.40f, 0.80f, 1.20f, 0.60f, -0.40f, 0.00f, -0.40f, -0.60f}, 0.40f, 0.65f, 1.00f, 2.6f, 30, 80, true},
    {"Punchy", {-0.30f, 0.40f, 0.30f, -0.30f, 0.00f, 0.40f, 0.70f, 0.60f}, 0.45f, 0.10f, 1.00f, 2.4f, 24, 100, true},
    {"Wide", {0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.30f, 0.70f, 1.80f}, 0.20f, 0.10f, 1.35f, 1.8f, 25, 150, true},
    {"Clean", {0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f}, 0.00f, 0.00f, 1.00f, 1.5f, 30, 200, true},
};
constexpr float kMeanRef[NB] = {5.99f, 6.80f, 4.30f, 1.68f, -0.50f, -3.09f, -6.03f, -9.16f};
