"""End-to-end emulator tests for the SD-backed Skipback ring buffer.

Covers:
  1. RAM vs SD byte-for-byte identical WAV reference test (Master source, continuous chirp song).
  2. Ring wrap & saving across the physical wrap boundary with WAV audio integrity check.
  3. Card ejection mid-capture: single error, no freeze, no retry loop, safe Record+Select afterwards.
  4. Preallocated SETTINGS/SKIPBACK.BIN reuse across reboots + CLMT lseek benchmark on 120 s (42 MB) / 240 s (84 MB).
  5. Heavy SD sample-streaming stress test (8 simultaneous 8 s stereo AudioClips):
     Skipback OFF vs Skipback ON diagnostic comparison.
"""

from __future__ import annotations

import hashlib
import math
import re
import shutil
import struct
import time
import wave
from pathlib import Path

from deluge_emu import sdcard
from deluge_emu.session import EmuSession

FAST_CLOCK = ("-icount", "shift=2,sleep=off")


def _community_xml(
    seconds: int,
    source: int = 1,
    record: int = 0,
    storage: int = 0,
) -> str:
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        "<runtimeFeatureSettings\n"
        '\tfirmwareVersion="c1.3.0"\n'
        '\tearliestCompatibleFirmware="4.1.3">\n'
        f'\t<setting name="skipback" value="{seconds}"></setting>\n'
        f'\t<setting name="skipbackSource" value="{source}"></setting>\n'
        f'\t<setting name="skipbackRecord" value="{record}"></setting>\n'
        f'\t<setting name="skipbackStorage" value="{storage}"></setting>\n'
        "</runtimeFeatureSettings>\n"
    )


def _make_card_dir(
    root: Path,
    seconds: int,
    source: int = 1,
    record: int = 0,
    storage: int = 0,
) -> Path:
    (root / "SETTINGS").mkdir(parents=True, exist_ok=True)
    (root / "SONGS").mkdir(parents=True, exist_ok=True)
    (root / "SETTINGS" / "CommunityFeatures.XML").write_text(
        _community_xml(seconds=seconds, source=source, record=record, storage=storage),
        encoding="utf-8",
    )
    return root


def _guest_wait(emu: EmuSession, seconds: float) -> None:
    """Advance deterministically by `seconds` on the QEMU virtual clock (as in drive.py)."""
    target = emu.dz.vclock_ns() + int(seconds * 1_000_000_000)
    n = 0
    while emu.dz.vclock_ns() < target:
        time.sleep(0.002)
        n += 1
        if n % 50 == 0:
            emu.check()
    emu.check()


def _guest_press(
    emu: EmuSession, name: str, hold_s: float = 0.1, gap_s: float = 0.15
) -> None:
    from delugemu._controls import CONTROLS

    c = CONTROLS[name]
    emu.dz.button(c["col"], c["row"], True)
    _guest_wait(emu, hold_s)
    emu.dz.button(c["col"], c["row"], False)
    _guest_wait(emu, gap_s)


def _guest_pad(
    emu: EmuSession, x: int, y: int, hold_s: float = 0.08, gap_s: float = 0.1
) -> None:
    emu.dz.pad_event(x, y, True)
    _guest_wait(emu, hold_s)
    emu.dz.pad_event(x, y, False)
    _guest_wait(emu, gap_s)


def _guest_chord(
    emu: EmuSession, names: list[str], hold_s: float = 0.12, gap_s: float = 0.2
) -> None:
    from delugemu._controls import CONTROLS

    for n in names:
        c = CONTROLS[n]
        emu.dz.button(c["col"], c["row"], True)
        _guest_wait(emu, 0.04)
    _guest_wait(emu, hold_s)
    for n in reversed(names):
        c = CONTROLS[n]
        emu.dz.button(c["col"], c["row"], False)
        _guest_wait(emu, 0.04)
    _guest_wait(emu, gap_s)


def _guest_turn(emu: EmuSession, enc_id: int, delta: int, gap_s: float = 0.15) -> None:
    step = 1 if delta > 0 else -1
    for _ in range(abs(delta)):
        emu.dz.encoder(enc_id, step)
        _guest_wait(emu, 0.03)
    _guest_wait(emu, gap_s)


def _guest_load_first_song(emu: EmuSession, timeout_guest_s: float = 15.0) -> None:
    """Open Song browser and load the first song on the card using guest-clock timing.

    Unlike DelugeSession.load_song(), this does not wait for wait_sd_idle(1.0) which
    cannot succeed when SD-backed Skipback (Always mode) writes every ~93 ms.
    """
    _guest_press(emu, "LOAD")
    _guest_wait(emu, 0.4)
    assert emu.dz.read_leds().get("LOAD"), "LOAD browser did not open"
    _guest_press(emu, "SELECT_ENC")
    deadline = emu.dz.vclock_ns() + int(timeout_guest_s * 1_000_000_000)
    while emu.dz.read_leds().get("LOAD"):
        assert emu.dz.vclock_ns() < deadline, f"song still loading:\n{emu.log_tail()}"
        _guest_wait(emu, 0.2)
    _guest_wait(emu, 0.5)


def _wav_rms(wav_bytes: bytes) -> tuple[int, float, float]:
    """Return (num_frames, rms_first_half, rms_second_half) for a 16-bit stereo WAV."""
    assert wav_bytes[:4] == b"RIFF" and wav_bytes[8:12] == b"WAVE"
    data_idx = wav_bytes.find(b"data")
    assert data_idx != -1, "missing WAV data chunk"
    data_len = struct.unpack_from("<I", wav_bytes, data_idx + 4)[0]
    pcm = wav_bytes[data_idx + 8 : data_idx + 8 + data_len]
    assert len(pcm) == data_len and data_len % 4 == 0
    num_frames = data_len // 4
    samples = struct.unpack(f"<{num_frames * 2}h", pcm)
    mid = num_frames
    rms1 = math.sqrt(sum(s * s for s in samples[:mid]) / max(1, mid))
    rms2 = math.sqrt(sum(s * s for s in samples[mid:]) / max(1, len(samples) - mid))
    return num_frames, rms1, rms2


def _parse_diag(log: str, tag: str) -> dict[str, int] | None:
    rx = re.compile(
        rf"skipback\[{re.escape(tag)}\]: mode=\w+ writes=(\d+) avg_write_us=(\d+) "
        r"max_write_us=(\d+) max_tail=(\d+) \((\d+)%\) overflows=(\d+) "
        r"yields_cluster=(\d+) late_clusters=(\d+) preview_underruns=(\d+)"
    )
    matches = list(rx.finditer(log))
    if not matches:
        return None
    m = matches[-1]
    return {
        "writes": int(m.group(1)),
        "avg_write_us": int(m.group(2)),
        "max_write_us": int(m.group(3)),
        "max_tail": int(m.group(4)),
        "max_tail_pct": int(m.group(5)),
        "overflows": int(m.group(6)),
        "yields_cluster": int(m.group(7)),
        "late_clusters": int(m.group(8)),
        "preview_underruns": int(m.group(9)),
    }


def _generate_audio_clips_song(
    card_dir: Path,
    song_name: str,
    num_tracks: int,
    duration_s: float,
    chirp: bool = False,
    chirp_window: tuple[float, float] | None = None,
) -> None:
    """Create a Song XML with `num_tracks` simultaneous stereo WAV AudioClips."""
    samples_dir = card_dir / "SAMPLES"
    samples_dir.mkdir(parents=True, exist_ok=True)
    rate = 44100
    num_frames = int(rate * duration_s)
    # timePerTimerTick=229 + timerTickFraction=-1342177280 => 229.6875 samples/tick => 192 ticks/sec (1.0x speed)
    clip_ticks = round(duration_s * 192.0)

    for i in range(1, num_tracks + 1):
        wav_path = samples_dir / f"STEM{i}.WAV"
        with wave.open(str(wav_path), "wb") as wf:
            wf.setnchannels(2)
            wf.setsampwidth(2)
            wf.setframerate(rate)
            if chirp:
                # Non-repeating stereo chirp so every millisecond has unique phase & frequency
                win_start, win_end = (
                    chirp_window if chirp_window is not None else (0.0, duration_s)
                )
                chunk = bytearray(rate * 4)
                f0 = 220.0 * i
                f1 = f0 + 880.0
                k = (f1 - f0) / max(0.1, win_end - win_start)
                for sec in range(int(duration_s)):
                    base = sec * rate
                    for j in range(rate):
                        t = (base + j) / rate
                        if win_start <= t < win_end:
                            dt = t - win_start
                            phase = 2.0 * math.pi * (f0 * dt + 0.5 * k * dt * dt)
                            l_val = int(12000.0 * math.sin(phase))
                            r_val = int(12000.0 * math.cos(phase * 1.01))
                        else:
                            l_val = 0
                            r_val = 0
                        struct.pack_into("<hh", chunk, j * 4, l_val, r_val)
                    wf.writeframes(chunk)
            else:
                freq = 110.0 * i
                tile = bytearray(rate * 4)
                for j in range(rate):
                    v = int(6000.0 * math.sin(2.0 * math.pi * freq * j / rate))
                    struct.pack_into("<hh", tile, j * 4, v, -v)
                for _ in range(int(duration_s)):
                    wf.writeframes(tile)

    tracks_xml = []
    clips_xml = []
    for i in range(1, num_tracks + 1):
        tracks_xml.append(
            f'\t\t<audioTrack name="AUDIO{i}" mode="Sampler" inputChannel="left" '
            f'outputRecordingIndex="0" isArmedForRecording="0" activeModFunction="0" '
            f'colour="{(i * 17) % 192}" modFXCurrentParam="feedback" currentFilterType="lpf" '
            f'modFXType="none" lpfMode="24dB" hpfMode="HPLadder" filterRoute="H2L">\n'
            f'\t\t\t<delay pingPong="1" analog="0" syncLevel="7" syncType="0" />\n'
            f'\t\t\t<sidechain attack="327244" release="936" syncLevel="6" syncType="0" />\n'
            f'\t\t\t<audioCompressor attack="83886080" release="83886080" thresh="0" '
            f'ratio="1073741824" compHPF="0" compBlend="2147483647" />\n'
            f'\t\t\t<stutter quantized="1" reverse="0" pingPong="0" />\n'
            f"\t\t</audioTrack>"
        )
        clips_xml.append(
            f'\t\t<audioClip trackName="AUDIO{i}" filePath="SAMPLES/STEM{i}.WAV" '
            f'startSamplePos="0" endSamplePos="{num_frames}" pitchSpeedIndependent="0" '
            f'attack="-2147483648" priority="1" overdubsShouldCloneAudioTrack="1" '
            f'isPlaying="1" isSoloing="0" isArmedForRecording="0" length="{clip_ticks}" '
            f'colourOffset="58" section="0">\n'
            f'\t\t\t<params reverbAmount="0x80000000" volume="0xC0000000" pan="0x00000000" '
            f'sidechainCompressorShape="0xDC28F5B2" modFXDepth="0x00000000" '
            f'modFXRate="0xE0000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" '
            f'bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x80000000" '
            f'compressorThreshold="0x00000000" arpeggiatorGate="0x7FFFFFFF" '
            f'noteProbability="0x7FFFFFFF" bassProbability="0x80000000" '
            f'swapProbability="0x80000000" glideProbability="0x80000000" '
            f'reverseProbability="0x80000000" chordProbability="0x80000000" '
            f'ratchetProbability="0x80000000" ratchetAmount="0x80000000" '
            f'sequenceLength="0x80000000" chordPolyphony="0x80000000" '
            f'rhythm="0x80000000" spreadVelocity="0x80000000" spreadGate="0x80000000" '
            f'spreadOctave="0x80000000" lpfMorph="0x80000000" hpfMorph="0x80000000" '
            f'tempo="0x00000000" arpeggiatorRate="0x00000000">\n'
            f'\t\t\t\t<delay rate="0x00000000" feedback="0x80000000" />\n'
            f'\t\t\t\t<lpf frequency="0x7FFFFFFF" resonance="0x80000000" />\n'
            f'\t\t\t\t<hpf frequency="0x80000000" resonance="0x80000000" />\n'
            f'\t\t\t\t<equalizer bass="0x00000000" treble="0x00000000" '
            f'bassFrequency="0x00000000" trebleFrequency="0x00000000" />\n'
            f"\t\t\t</params>\n"
            f"\t\t</audioClip>"
        )

    song_xml = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" '
        'arrangementAutoScrollOn="0" xScroll="0" xZoom="24" yScrollSongView="0" '
        'yScrollArrangementView="0" xScrollArrangementView="0" xZoomArrangementView="192" '
        'timePerTimerTick="229" timerTickFraction="-1342177280" rootNote="0" '
        'inputTickMagnitude="2" swingAmount="0" swingInterval="7" affectEntire="0" '
        'activeModFunction="1" modFXCurrentParam="feedback" currentFilterType="lpf" '
        'modFXType="none" lpfMode="24dB" hpfMode="HPLadder" filterRoute="H2L" '
        'songGridScrollX="0" songGridScrollY="0" sessionLayout="0">\n'
        "\t<modeNotes><modeNote>0</modeNote><modeNote>2</modeNote><modeNote>4</modeNote>"
        "<modeNote>5</modeNote><modeNote>7</modeNote><modeNote>9</modeNote><modeNote>11</modeNote></modeNotes>\n"
        '\t<reverb roomSize="1288489856" dampening="1546188288" width="2147483647" hpf="0" '
        'lpf="2147483647" pan="0" model="1"><compressor attack="0" release="0" '
        'volume="-21474836" shape="-601295438" syncLevel="2" /></reverb>\n'
        '\t<delay pingPong="1" analog="0" syncLevel="7" syncType="0" />\n'
        '\t<sidechain attack="327244" release="936" syncLevel="6" syncType="0" />\n'
        '\t<audioCompressor attack="83886080" release="83886080" thresh="0" ratio="1073741824" '
        'compHPF="0" compBlend="2147483647" />\n'
        '\t<stutter quantized="1" reverse="0" pingPong="0" />\n'
        '\t<songParams reverbAmount="0x80000000" volume="0x00000000" pan="0x00000000" '
        'sidechainCompressorShape="0xDC28F5B2" modFXDepth="0x00000000" modFXRate="0xE0000000" '
        'stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" '
        'modFXOffset="0x00000000" modFXFeedback="0x80000000" compressorThreshold="0x00000000" '
        'arpeggiatorGate="0x7FFFFFFF" noteProbability="0x7FFFFFFF" bassProbability="0x80000000" '
        'swapProbability="0x80000000" glideProbability="0x80000000" reverseProbability="0x80000000" '
        'chordProbability="0x80000000" ratchetProbability="0x80000000" ratchetAmount="0x80000000" '
        'sequenceLength="0x80000000" chordPolyphony="0x80000000" rhythm="0x80000000" '
        'spreadVelocity="0x80000000" spreadGate="0x80000000" spreadOctave="0x80000000" '
        'lpfMorph="0x80000000" hpfMorph="0x80000000" tempo="0x00002EE0" arpeggiatorRate="0x00000000">'
        '<delay rate="0x00000000" feedback="0x80000000" />'
        '<lpf frequency="0x7FFFFFFF" resonance="0x80000000" />'
        '<hpf frequency="0x80000000" resonance="0x80000000" />'
        '<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" '
        'trebleFrequency="0x00000000" /></songParams>\n'
        "\t<instruments>\n" + "\n".join(tracks_xml) + "\n\t</instruments>\n"
        "\t<sessionClips>\n" + "\n".join(clips_xml) + "\n\t</sessionClips>\n"
        "</song>\n"
    )
    (card_dir / "SONGS").mkdir(parents=True, exist_ok=True)
    (card_dir / "SONGS" / song_name).write_text(song_xml, encoding="utf-8")


def _run_reference_capture(
    card_dir: Path, name: str, out_wav: Path
) -> tuple[bytes, str]:
    """Run identical capture in RAM or SD mode and return (wav_bytes, serial_log)."""
    with EmuSession.start(
        name=name,
        sd=card_dir,
        extra_qemu=FAST_CLOCK,
        boot_wait=0,
    ) as emu:
        _guest_wait(emu, 4.0)
        assert "going into main loop" in emu.log(), emu.log_tail()
        _guest_load_first_song(emu)
        # Enter row-0 AudioClip so Track-mode Skipback selects AUDIO1 (pre-dither, 100% deterministic)
        _guest_pad(emu, 0, 0)
        _guest_wait(emu, 0.2)

        # Play 5.0 s clip whose chirp occupies [0.2 s, 3.8 s) and stop in the [3.8 s, 5.0 s) silence tail.
        # In Always mode (capture.playing == false after stop), suggest() anchors both start and end
        # to the exact first/last chirp sample above kSilence, immune to button-timing jitter.
        _guest_press(emu, "PLAY")
        _guest_wait(emu, 4.0)
        _guest_press(emu, "PLAY")
        _guest_wait(emu, 0.4)

        _guest_chord(emu, ["RECORD", "SELECT_ENC"])
        _guest_wait(emu, 0.4)
        _guest_press(emu, "SAVE")
        _guest_wait(emu, 2.0)

        log = emu.log()
        assert "skipback: saved main=0" in log, f"Save did not write REC00000:\n{log}"
        assert emu.sd_image is not None
        sdcard.extract(emu.sd_image, "/SAMPLES/SKIPBACK/REC00000.WAV", out_wav)
        return out_wav.read_bytes(), log


def test_skipback_ram_vs_sd_wav_byte_identical(tmp_path: Path):
    """Reference test: identical script in RAM vs SD mode produces byte-for-byte identical WAV."""
    from conftest import _require_built

    _require_built()
    ram_card = _make_card_dir(
        tmp_path / "ram_card", seconds=30, source=0, record=0, storage=1
    )
    _generate_audio_clips_song(
        ram_card,
        "CHIRP.XML",
        num_tracks=1,
        duration_s=5.0,
        chirp=True,
        chirp_window=(0.2, 3.8),
    )

    sd_card = _make_card_dir(
        tmp_path / "sd_card", seconds=30, source=0, record=0, storage=0
    )
    _generate_audio_clips_song(
        sd_card,
        "CHIRP.XML",
        num_tracks=1,
        duration_s=5.0,
        chirp=True,
        chirp_window=(0.2, 3.8),
    )

    wav_ram, log_ram = _run_reference_capture(
        ram_card, "skipback_ref_ram", tmp_path / "ram.wav"
    )
    wav_sd, log_sd = _run_reference_capture(
        sd_card, "skipback_ref_sd", tmp_path / "sd.wav"
    )

    assert "skipback[freeze]: mode=RAM" in log_ram
    assert "skipback[freeze]: mode=SD" in log_sd
    d_sd = _parse_diag(log_sd, "freeze")
    assert d_sd is not None and d_sd["writes"] >= 40 and d_sd["overflows"] == 0, log_sd

    frames_ram, rms1_ram, rms2_ram = _wav_rms(wav_ram)
    frames_sd, rms1_sd, rms2_sd = _wav_rms(wav_sd)
    sha_ram = hashlib.sha256(wav_ram).hexdigest()
    sha_sd = hashlib.sha256(wav_sd).hexdigest()
    print(
        f"\n[RAM vs SD ref] frames={frames_ram}/{frames_sd} bytes={len(wav_ram)}/{len(wav_sd)} "
        f"rms=({rms1_ram:.1f},{rms2_ram:.1f}) sha256={sha_ram[:16]} vs {sha_sd[:16]}"
    )
    assert frames_ram >= 44100 * 3, f"WAV too short: {frames_ram} frames"
    assert rms1_ram > 500.0 and rms2_ram > 500.0, (
        f"WAV unexpectedly quiet: {rms1_ram}, {rms2_ram}"
    )
    assert wav_ram == wav_sd, (
        f"RAM vs SD WAV mismatch! len_ram={len(wav_ram)} ({sha_ram[:12]}) "
        f"vs len_sd={len(wav_sd)} ({sha_sd[:12]}), "
        f"frames={frames_ram}/{frames_sd}, rms=({rms1_ram:.1f},{rms2_ram:.1f})/({rms1_sd:.1f},{rms2_sd:.1f})"
    )


def test_skipback_sd_wrap_wav_integrity(tmp_path: Path):
    """Verify ring wrap and saving a range spanning the physical wrap boundary yields valid audio."""
    from conftest import _require_built

    _require_built()
    card = _make_card_dir(
        tmp_path / "wrap_card", seconds=6, source=1, record=0, storage=0
    )
    _generate_audio_clips_song(
        card, "CHIRP.XML", num_tracks=1, duration_s=10.0, chirp=True
    )
    out_wav = tmp_path / "wrap.wav"

    with EmuSession.start(
        name="skipback_wrap_integrity",
        sd=card,
        extra_qemu=FAST_CLOCK,
        boot_wait=0,
    ) as emu:
        _guest_wait(emu, 3.0)
        assert "skipback: sd active" in emu.log()
        _guest_load_first_song(emu)

        # 6 s SD ring: play 8.5 s so ring wraps at 6.0 s and retained [2.5 s, 8.5 s) crosses wrap
        _guest_press(emu, "PLAY")
        _guest_wait(emu, 8.5)
        _guest_press(emu, "PLAY")
        _guest_wait(emu, 0.3)

        _guest_chord(emu, ["RECORD", "SELECT_ENC"])
        _guest_wait(emu, 0.4)
        # Audition preview from wrapped SD ring
        _guest_pad(emu, 17, 0)
        _guest_wait(emu, 1.0)
        _guest_press(emu, "SAVE")
        _guest_wait(emu, 2.0)

        log = emu.log()
        assert "skipback: saved main=0" in log, log
        d = _parse_diag(log, "freeze")
        assert d is not None
        print(f"\n[SD wrap 6s] diag={d}")
        assert d["writes"] >= 65, f"expected >= 65 writes (wrap > 6 s), got {d}"
        assert d["overflows"] == 0, f"unexpected tail overflow: {d}"
        assert d["preview_underruns"] == 0, (
            f"preview underrun during wrapped playback: {d}"
        )

        assert emu.sd_image is not None
        sdcard.extract(emu.sd_image, "/SAMPLES/SKIPBACK/REC00000.WAV", out_wav)

    frames, rms1, rms2 = _wav_rms(out_wav.read_bytes())
    print(
        f"[SD wrap WAV] frames={frames} ({frames / 44100:.2f}s) rms1={rms1:.1f} rms2={rms2:.1f}"
    )
    assert frames >= 44100 * 4, (
        f"expected >= 4 s saved across wrap, got {frames} frames"
    )
    assert rms1 > 500.0 and rms2 > 500.0, (
        f"expected loud audio on both sides of wrap: {rms1}, {rms2}"
    )


def test_skipback_sd_reuses_file_and_clmt_speedup(tmp_path: Path):
    """Verify SETTINGS/SKIPBACK.BIN reuse across reboots and measure lseek without vs with CLMT on 42 MB & 84 MB."""
    from conftest import _require_built

    _require_built()
    # 120 s = 42.34 MB file
    card_120 = _make_card_dir(
        tmp_path / "card_120", seconds=120, source=1, record=0, storage=0
    )
    saved_img = tmp_path / "reused_120.img"

    with EmuSession.start(
        name="skipback_alloc_120s_boot1",
        sd=card_120,
        extra_qemu=FAST_CLOCK,
        boot_wait=0,
    ) as emu:
        _guest_wait(emu, 10.0)
        log1 = emu.log()
        assert "skipback: sd ready" in log1 and "(allocated)" in log1, log1
        assert emu.sd_image is not None
        shutil.copy2(emu.sd_image, saved_img)

    m120 = re.search(r"file=(\d+) B.*lseek_no_clmt=(\d+) us lseek_clmt=(\d+) us", log1)
    assert m120 is not None, log1
    print(
        f"\n[skipback lseek 120s ({int(m120.group(1)) / 1e6:.2f} MB)] "
        f"without CLMT: {m120.group(2)} us, with CLMT: {m120.group(3)} us"
    )
    assert int(m120.group(3)) < int(m120.group(2))

    # Second boot on SAME SD image: reuses 42 MB file instantly (0 reallocation writes)
    with EmuSession.start(
        name="skipback_alloc_120s_boot2",
        sd=saved_img,
        extra_qemu=FAST_CLOCK,
        boot_wait=0,
    ) as emu:
        _guest_wait(emu, 3.0)
        log2 = emu.log()
        assert "skipback: sd ready" in log2 and "(reused)" in log2, log2

    # 240 s = 84.67 MB file
    card_240 = _make_card_dir(
        tmp_path / "card_240", seconds=240, source=1, record=0, storage=0
    )
    with EmuSession.start(
        name="skipback_alloc_240s",
        sd=card_240,
        extra_qemu=FAST_CLOCK,
        boot_wait=0,
    ) as emu:
        _guest_wait(emu, 18.0)
        log240 = emu.log()
        assert "skipback: sd ready" in log240 and "(allocated)" in log240, log240
    m240 = re.search(
        r"file=(\d+) B.*clmt=(\d+) \((\d+) B\).*lseek_no_clmt=(\d+) us lseek_clmt=(\d+) us",
        log240,
    )
    assert m240 is not None, log240
    print(
        f"[skipback lseek 240s ({int(m240.group(1)) / 1e6:.2f} MB)] clmt={m240.group(2)} ({m240.group(3)} B) "
        f"without CLMT: {m240.group(4)} us, with CLMT: {m240.group(5)} us"
    )
    assert int(m240.group(5)) < int(m240.group(4))


def test_skipback_sd_eject_no_retry_loop(tmp_path: Path):
    """Card ejection stops Skipback cleanly with one error, no freeze, and no retry loop."""
    from conftest import _require_built

    _require_built()
    with EmuSession.start(
        name="skipback_eject_check",
        sd="skipback_sd",
        extra_qemu=FAST_CLOCK,
        boot_wait=0,
    ) as emu:
        _guest_wait(emu, 4.0)
        assert "skipback: sd active" in emu.log()
        _guest_press(emu, "PLAY")
        _guest_wait(emu, 1.5)

        blocks = emu.dz.q.execute("query-block") or []
        sd_dev = next(
            (b["device"] for b in blocks if "sd" in b.get("device", "")), None
        )
        assert sd_dev
        emu.dz.q.execute("eject", device=sd_dev, force=True)

        _guest_wait(emu, 2.0)
        _guest_chord(emu, ["RECORD", "SELECT_ENC"])
        _guest_wait(emu, 0.5)

        log = emu.log()
        assert log.count("skipback[sd_error]") == 1, (
            f"expected exactly 1 sd_error, got:\n{log}"
        )
        assert "E258" not in log and "E259" not in log and "freezeWithError" not in log


def test_skipback_sd_heavy_streaming_off_vs_on(tmp_path: Path):
    """Compare heavy 8-track simultaneous SD AudioClip streaming with Skipback OFF vs ON (SD mode)."""
    from conftest import _require_built

    _require_built()
    card_off = _make_card_dir(
        tmp_path / "stream_off", seconds=0, source=1, record=0, storage=0
    )
    _generate_audio_clips_song(
        card_off, "STREAM8.XML", num_tracks=8, duration_s=8.0, chirp=False
    )

    card_on = _make_card_dir(
        tmp_path / "stream_on", seconds=30, source=1, record=0, storage=0
    )
    _generate_audio_clips_song(
        card_on, "STREAM8.XML", num_tracks=8, duration_s=8.0, chirp=False
    )

    def run_stream(card: Path, name: str, expect_sd: bool) -> str:
        with EmuSession.start(
            name=name,
            sd=card,
            extra_qemu=FAST_CLOCK,
            boot_wait=0,
        ) as emu:
            _guest_wait(emu, 4.0)
            if expect_sd:
                assert "skipback: sd active" in emu.log(), emu.log_tail()
            _guest_load_first_song(emu)
            _guest_press(emu, "PLAY")
            _guest_wait(emu, 7.0)
            _guest_press(emu, "PLAY")
            _guest_wait(emu, 0.3)
            if expect_sd:
                _guest_chord(emu, ["RECORD", "SELECT_ENC"])
                _guest_wait(emu, 0.4)
                _guest_press(emu, "BACK")
                _guest_wait(emu, 0.2)
            return emu.log()

    log_off = run_stream(card_off, "skipback_stream_off", expect_sd=False)
    log_on = run_stream(card_on, "skipback_stream_on", expect_sd=True)

    late_off = len(re.findall(r"^late  ", log_off, re.MULTILINE))
    late_on = len(re.findall(r"^late  ", log_on, re.MULTILINE))
    d_on = _parse_diag(log_on, "freeze")
    assert d_on is not None, log_on

    print(
        f"\n[heavy 8-track streaming] OFF late_clusters={late_off} | "
        f"ON late_clusters={late_on} diag={d_on}"
    )
    assert (
        "E258" not in log_on
        and "E259" not in log_on
        and "freezeWithError" not in log_on
    )
    assert d_on["writes"] >= 60, (
        f"expected >= 60 SD writes during 7s playback, got {d_on}"
    )
    assert d_on["overflows"] == 0, f"unexpected tail overflow during streaming: {d_on}"
    assert late_on <= late_off, (
        f"Skipback SD mode caused extra late streaming clusters: OFF={late_off}, ON={late_on}, diag={d_on}"
    )


def _guest_turn_count_sd(emu: EmuSession, enc_id: int, delta: int) -> int:
    """SD commands the firmware issues while handling one encoder turn (and the redraw it causes)."""
    before = emu.dz.sd_command_count()
    emu.dz.encoder(enc_id, delta)
    _guest_wait(emu, 0.6)
    return emu.dz.sd_command_count() - before


def test_skipback_sd_screen_redraw_reads_no_card(tmp_path: Path):
    """Moving a marker or scrolling redraws the waveform from the block peaks in RAM, not from the card.

    Regression: each redraw used to read ~31 windows of 32 KiB (93 SD commands) to get the columns' edges exact.
    """
    from conftest import _require_built

    _require_built()
    card = _make_card_dir(tmp_path / "card", seconds=30, source=1, record=0, storage=0)
    with EmuSession.start(
        name="skipback_sd_redraw", sd=card, extra_qemu=FAST_CLOCK, boot_wait=0
    ) as emu:
        _guest_wait(
            emu, 12.0
        )  # More than the RAM tail holds, so most of it is on the card
        _guest_chord(emu, ["RECORD", "SELECT_ENC"])
        _guest_wait(emu, 1.0)
        assert "skipback[freeze]: mode=SD" in emu.log(), emu.log_tail()
        before = emu.dz.sd_command_count()
        _guest_wait(emu, 1.0)
        assert emu.dz.sd_command_count() == before, "the open screen touched the card"
        counts = {
            "select+1": _guest_turn_count_sd(emu, 3, 1),
            "select-1": _guest_turn_count_sd(emu, 3, -1),
            "scroll+1": _guest_turn_count_sd(emu, 1, 1),
            "scroll-1": _guest_turn_count_sd(emu, 1, -1),
        }
        print(f"\n[skipback redraw] SD commands per action: {counts}")
        assert all(c == 0 for c in counts.values()), counts
        _guest_press(emu, "BACK")


def test_skipback_sd_file_grows_without_writing_and_goes_when_unused(tmp_path: Path):
    """The ring file is grown by its cluster chain, not by writing zeros, and is deleted once the setting is RAM."""
    from conftest import _require_built

    _require_built()
    card = _make_card_dir(
        tmp_path / "card_240", seconds=240, source=1, record=0, storage=0
    )
    saved_img = tmp_path / "with_ring.img"
    with EmuSession.start(
        name="skipback_sd_grow_240", sd=card, extra_qemu=FAST_CLOCK, boot_wait=0
    ) as emu:
        m = emu.wait_for_log(
            r"(\d+\.\d+): .*skipback: sd ready file=(\d+) B \(allocated\)", timeout=120
        )
        ready_at = float(m.group(1))
        size = int(m.group(2))
        print(
            f"\n[skipback grow 240s] {size / 1e6:.1f} MB ready at guest {ready_at:.2f} s"
        )
        # Writing 84.7 MB of zeros took ~12 s of guest time; growing the chain takes a fraction of that
        assert ready_at < 8.0, f"ring file took until {ready_at} s to be ready"
        _guest_wait(emu, 1.0)
        assert "sd_error" not in emu.log()
        shutil.copy2(emu.sd_image, saved_img)
    assert "SKIPBACK" in sdcard.listdir(saved_img, "/SETTINGS").upper()

    # Same card, setting now RAM: the file goes
    sdcard.extract(saved_img, "/SETTINGS/CommunityFeatures.XML", tmp_path / "cf.xml")
    (tmp_path / "cf.xml").write_text(
        _community_xml(seconds=60, source=1, record=0, storage=1), encoding="utf-8"
    )
    import subprocess

    subprocess.run(
        [
            "mcopy",
            "-o",
            "-i",
            str(saved_img),
            str(tmp_path / "cf.xml"),
            "::SETTINGS/CommunityFeatures.XML",
        ],
        check=True,
    )
    with EmuSession.start(
        name="skipback_sd_delete_on_ram",
        sd=saved_img,
        extra_qemu=FAST_CLOCK,
        boot_wait=0,
    ) as emu:
        _guest_wait(emu, 6.0)
        assert "sd_error" not in emu.log()
        after_img = tmp_path / "after_ram.img"
        shutil.copy2(emu.sd_image, after_img)
    assert "SKIPBACK" not in sdcard.listdir(after_img, "/SETTINGS").upper(), (
        sdcard.listdir(after_img, "/SETTINGS")
    )


def test_skipback_legacy_length_becomes_next_option(tmp_path: Path):
    """A length saved by older firmware (10 s) isn't an option any more: it's read as 30 s, which the menu can show."""
    from conftest import _require_built

    _require_built()
    card = _make_card_dir(tmp_path / "card", seconds=10, source=1, record=0, storage=0)
    with EmuSession.start(
        name="skipback_legacy_length", sd=card, extra_qemu=FAST_CLOCK, boot_wait=0
    ) as emu:
        emu.wait_for_log(r"skipback: sd active 30s", timeout=60)
