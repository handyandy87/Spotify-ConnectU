# Makes test/vectors/tone.ogg, the Ogg Vorbis file the player tests decode: 6 s of 44.1 kHz stereo,
# a 440 Hz tone on the left and 660 Hz on the right, each fading in and out. Needs python3 with
# numpy and soundfile, whose libsndfile carries libvorbis's encoder.
#   python3 test/make-tone.py test/vectors/tone.ogg
import sys

import numpy as np
import soundfile

RATE = 44100
SECONDS = 6
t = np.arange(RATE * SECONDS) / RATE
level = 0.4 + 0.3 * np.sin(2 * np.pi * 0.5 * t)
left = level * np.sin(2 * np.pi * 440 * t)
right = level * np.sin(2 * np.pi * 660 * t)
soundfile.write(sys.argv[1], np.stack([left, right], axis=1), RATE, format="OGG", subtype="VORBIS",
    compression_level=0.6)
