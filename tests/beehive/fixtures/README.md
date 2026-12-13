# Beehive test fixtures

Fake discs, no real game. Made by the Beehive packager's
`packager/tests/fixtures/make_test_disc.py` (https://github.com/moroboshi69/beehive):

- `test-pcecd.chd`: a fake PC Engine CD laid out like real ones (audio, a data track with a
  stored pregap, an audio track whose stored pregap holds a tone, a second data track
  ending in an all-zero sector, a last audio track after an unstored pregap).
- `test-pcecd.hive`: `beehive pack test-pcecd.chd` (Handheld quality).
- `test-segacd.hive`: a fake Sega CD packed the same way, which this core must refuse.
