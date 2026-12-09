#!/usr/bin/env python3
"""Verified opened-source lookup, atomic publication and owned process races."""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import struct
import subprocess
import sys
import tempfile


def main():
    build, driver, barrier = map(Path, sys.argv[1:4])
    route = sys.argv[4]
    cli = Path(sys.argv[5])
    encoder = shutil.which("ffmpeg")
    assert encoder, "test-only ffmpeg is required"
    cases = 0
    processes = []
    observations = []

    def passed(name):
        nonlocal cases
        cases += 1
        print("PASS " + name, flush=True)

    with tempfile.TemporaryDirectory(prefix="edit-video-index-publication-", dir=build / "tests") as scratch:
        root = Path(scratch)
        env = dict(os.environ, XDG_CACHE_HOME=str(root / "cache"), HOME=str(root / "home"))
        frames = [bytes([n + 10, 70, 200 - n]) * (32 * 24) for n in range(30)]
        other_frames = [bytes([200 - n, 40, n + 10]) * (32 * 24) for n in range(30)]
        movies = []
        for name, pixels in (("first", frames), ("other", other_frames)):
            raw, movie = root / (name + ".rgb"), root / (name + ".mov")
            raw.write_bytes(b"".join(pixels))
            tool_env = env.copy()
            tool_env.pop("LD_LIBRARY_PATH", None)
            result = subprocess.run([encoder, "-v", "error", "-nostdin", "-f", "rawvideo", "-pixel_format", "rgb24",
                                     "-video_size", "32x24", "-framerate", "25", "-i", str(raw), "-c:v", "rawvideo",
                                     "-threads", "1", str(movie)], env=tool_env, capture_output=True, timeout=30)
            assert result.returncode == 0, result.stderr
            movies.append(movie)
        first, other = movies
        assert first.stat().st_size == other.stat().st_size
        source_bytes = first.read_bytes()
        other_bytes = other.read_bytes()
        source_digest = hashlib.sha256(source_bytes).hexdigest()
        other_digest = hashlib.sha256(other_bytes).hexdigest()

        def q(n):
            return {"num": n, "den": 1}

        doc = {"format": "freej-edit", "version": 2, "id": "Index", "revision": 1,
               "assets": [{"id": "source", "path": first.name}], "tracks": [{"id": "video", "kind": "video"}],
               "clips": [{"id": "picture", "asset": "source", "track": "video", "stream": 0, "at": q(0),
                          "range": {"unit": "frames", "start": 0, "end": 30}, "fade_in": q(0), "fade_out": q(0),
                          "transform": {"fit": "fit", "rotation": 0, "crop": None}}],
               "canvas": {"width": 32, "height": 24}, "cadence": q(25), "audio": {"sample_rate": 48000, "channels": 1}}
        project = root / "project.json"
        project.write_text(json.dumps(doc))

        def wrapped(extra=None):
            value = dict(env, **(extra or {}))
            if route == "preload":
                value["LD_PRELOAD"] = str(barrier)
            return value

        def call(mode="project", path=project, call_env=None, ok=True):
            result = subprocess.run([str(driver), mode, str(path)], env=call_env or env, capture_output=True, timeout=15)
            assert result.returncode == (0 if ok else 1), (result.returncode, result.stdout, result.stderr)
            value = json.loads(result.stdout)
            assert value["ok"] is ok, value
            observe(value, f"{mode}/{path.name}")
            return value

        def observe(value, label):
            observation = {key: value[key] for key in ("ok", "source_digest", "stats", "pictures", "pixels", "code") if key in value}
            observation.update(label=label, frames=len(value.get("frames", [])))
            observations.append(observation)
            print("OBSERVATION " + json.dumps(observation, sort_keys=True), flush=True)

        def oracle(value, pixels=frames, digest=source_digest, hash_bytes=2 * len(source_bytes)):
            assert value["source_digest"] == digest, value
            for picture in value.get("pictures", []):
                n = picture["frame"] % 30
                r, g, b = pixels[n][:3]
                expected = struct.pack("<I", 0xff000000 | r << 16 | g << 8 | b) * (32 * 24)
                assert picture["pixels_sha256"] == hashlib.sha256(expected).hexdigest(), picture
            for picture in value.get("pixels", []):
                assert picture["rgb_sha256"] == hashlib.sha256(pixels[picture["frame"]]).hexdigest(), picture
            assert value["stats"]["hash_bytes"] == hash_bytes, value["stats"]

        cold = call()
        oracle(cold)
        entry = Path(cold["entry"])
        encoded = entry.read_bytes()
        assert cold["stats"] == dict(hash_bytes=2 * len(source_bytes), scan_frames=30, builds=1,
                                     disk_hits=0, memory_hits=0, misses=1, published=1, publication_failures=0)
        warm = call()
        oracle(warm)
        assert warm["frames"] == cold["frames"] and warm["pictures"] == cold["pictures"]
        assert warm["stats"]["disk_hits"] == 1 and warm["stats"]["scan_frames"] == 0
        passed("fresh processes: empty store scans/publishes once; verified disk hit scans zero; exact fields and composed pixel oracle")

        sampled = root / "sampled.mov"
        # A valid padding atom gives us unsampled bytes we can change without altering decoded pictures.
        padding = 256 * 1024
        sampled.write_bytes(source_bytes + struct.pack(">I4s", padding, b"free") + bytes(padding - 8))
        sampled_bytes = sampled.read_bytes()
        sampled_sha = hashlib.sha256(sampled_bytes).hexdigest()
        preview_cold = call("preview-source", sampled)
        oracle(preview_cold, digest=sampled_sha, hash_bytes=2 * len(sampled_bytes))
        assert preview_cold["stats"]["builds"] == 1
        preview_warm = call("preview-source", sampled)
        oracle(preview_warm, digest=sampled_sha, hash_bytes=0)
        assert preview_warm["stats"]["disk_hits"] == 1 and preview_warm["stats"]["scan_frames"] == 0
        assert preview_warm["frames"] == preview_cold["frames"]
        strict = call("source", sampled)
        oracle(strict, digest=sampled_sha, hash_bytes=2 * len(sampled_bytes))
        passed("preview warm open reuses the full SHA-256 without a full read; watched verification still reads the source")

        hint, = (root / "cache/freej/source-fingerprint/v1").iterdir()
        hint_bytes = hint.read_bytes()
        hint.write_bytes(hint_bytes[:64] + (b"f" if hint_bytes[64:65] == b"0" else b"0") + hint_bytes[65:])
        repaired = call("preview-source", sampled)
        oracle(repaired, digest=sampled_sha, hash_bytes=len(sampled_bytes))
        assert repaired["stats"]["disk_hits"] == 1
        assert hint.read_bytes() == hint_bytes
        passed("bad hint checksum falls back to one full read and repairs the entry")

        stamp = sampled.stat()
        with sampled.open("r+b") as output:
            output.seek(128 * 1024)
            output.write(b"x")
        os.utime(sampled, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        current = sampled.stat()
        current_bytes = sampled.read_bytes()
        assert (current.st_ino, current.st_size, current.st_mtime_ns) == (stamp.st_ino, stamp.st_size, stamp.st_mtime_ns)
        assert current.st_ctime_ns != stamp.st_ctime_ns
        assert current_bytes[:65536] == sampled_bytes[:65536] and current_bytes[-65536:] == sampled_bytes[-65536:]
        new_sha = hashlib.sha256(current_bytes).hexdigest()
        assert new_sha != sampled_sha
        rescanned = call("preview-source", sampled)
        oracle(rescanned, digest=new_sha, hash_bytes=2 * len(sampled_bytes))
        assert rescanned["stats"]["builds"] == 1 and rescanned["entry"] != preview_cold["entry"]
        passed("ctime invalidates the sampled hint after a same-size in-place unsampled edit with restored mtime")

        duplicate = json.loads(json.dumps(doc))
        duplicate["clips"].append(dict(duplicate["clips"][0], id="second", at={"num": 6, "den": 5}))
        duplicate_path = root / "duplicate.json"
        duplicate_path.write_text(json.dumps(duplicate))
        entry.unlink()
        repeated = call(path=duplicate_path)
        oracle(repeated)
        assert repeated["stats"]["builds"] == 1 and repeated["stats"]["scan_frames"] == 30
        passed("multiple clips of one source/stream scan once per load")

        offline_cache = root / "offline-cache"
        offline = call("offline", call_env=dict(env, XDG_CACHE_HOME=str(offline_cache)))
        assert offline["stats"]["scan_frames"] == 30 and offline["stats"]["disk_hits"] == 0
        assert not offline_cache.exists()
        public = subprocess.run([str(cli), "edit", "validate", str(project), "--json"], env=env,
                                capture_output=True, timeout=15)
        assert public.returncode == 0 and json.loads(public.stdout)["ok"]
        passed("ordinary offline/public validation path remains uncached and preserves JSON output")

        for name, damaged in (("corrupt", encoded[:200] + bytes([encoded[200] ^ 1]) + encoded[201:]),
                              ("incompatible", encoded[:8] + struct.pack("<Q", 999) + encoded[16:])):
            entry.write_bytes(damaged)
            value = call()
            oracle(value)
            assert value["stats"]["scan_frames"] == 30 and value["stats"]["published"] == 1
            assert entry.read_bytes() == encoded
            passed(f"{name} store entry is a verified scan fallback and complete replacement")

        for kind in ("fifo", "directory", "symlink"):
            entry.unlink()
            target = root / "outside-target"
            target.write_bytes(b"keep")
            if kind == "fifo":
                os.mkfifo(entry)
            elif kind == "directory":
                entry.mkdir()
            else:
                entry.symlink_to(target)
            value = call()
            oracle(value)
            assert value["stats"]["scan_frames"] == 30
            assert value["stats"]["publication_failures"] == (1 if kind == "directory" else 0)
            assert target.read_bytes() == b"keep"
            if kind == "directory":
                entry.rmdir()
                entry.write_bytes(encoded)
            passed(f"nonregular {kind} entry is a bounded miss; normal scan/composition remains usable")

        unusable = root / "unusable-cache-root"
        unusable.write_text("regular file, not directory")
        value = call(call_env=dict(env, XDG_CACHE_HOME=str(unusable)))
        oracle(value)
        assert value["stats"]["publication_failures"] == 1
        passed("unusable cache root keeps the verified in-memory result")
        aliases = json.loads(json.dumps(duplicate))
        aliases["assets"].append(dict(aliases["assets"][0], id="alias"))
        aliases["clips"][1]["asset"] = "alias"
        alias_path = root / "aliases.json"
        alias_path.write_text(json.dumps(aliases))
        alias = call(path=alias_path, call_env=dict(env, XDG_CACHE_HOME=str(unusable)))
        assert alias["stats"]["hash_bytes"] == 4 * len(source_bytes)
        assert alias["stats"]["scan_frames"] == 30 and alias["stats"]["builds"] == 1
        assert alias["pictures"] == repeated["pictures"]
        passed("verified duplicate asset aliases share one source/stream scan even with unusable store")
        entry.unlink()
        value = call(call_env=wrapped({"FREEJ_TEST_INDEX_FAIL_FSYNC": "1"}))
        oracle(value)
        assert value["stats"]["publication_failures"] == 1 and not entry.exists()
        assert not list(entry.parent.glob(".freej-video-index-*"))
        passed("failed pending-file sync falls back without publication or leftover owned temporary file")
        value = call(call_env=wrapped({"FREEJ_TEST_INDEX_FAIL_RENAME": "1"}))
        oracle(value)
        assert value["stats"]["publication_failures"] == 1 and not entry.exists()
        assert not list(entry.parent.glob(".freej-video-index-*"))
        passed("failed atomic rename falls back and removes its owned temporary file")

        call()
        before = first.stat()
        first.write_bytes(other_bytes)
        os.utime(first, ns=(before.st_atime_ns, before.st_mtime_ns))
        replaced = call()
        oracle(replaced, other_frames, other_digest)
        assert replaced["stats"]["disk_hits"] == 0 and replaced["stats"]["scan_frames"] == 30
        assert replaced["entry"] != cold["entry"]
        assert first.stat().st_size == before.st_size and first.stat().st_mtime_ns == before.st_mtime_ns
        first.write_bytes(source_bytes)
        passed("fresh full digest rejects same-size source replacement with restored mtime")

        link = root / "source-link.mov"
        link.symlink_to(first)
        with subprocess.Popen([str(driver), "pinned", str(link)], env=env, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as pinned:
            try:
                assert select.select([pinned.stdout], [], [], 10)[0], "opened-source gate did not arrive"
                assert json.loads(pinned.stdout.readline())["opened_digest"] == source_digest
                pending = root / "next-link"
                pending.symlink_to(other)
                pending.replace(link)
                stdout, stderr = pinned.communicate(b"G", timeout=15)
                assert pinned.returncode == 0, stderr
                pinned_result = json.loads(stdout)
                observe(pinned_result, "pinned/path-replacement")
                oracle(pinned_result)
            finally:
                if pinned.poll() is None:
                    pinned.kill()
                pinned.wait(timeout=5)
        changed_path = call("source", link)
        oracle(changed_path, other_frames, other_digest)
        passed("pathname replacement after open retains pinned-source index/pictures; fresh open identifies different bytes")

        class Held:
            def __init__(self, process, notify, release, phase):
                self.process, self.notify, self.release, self.phase = process, notify, release, phase

            def entered(self):
                assert select.select([self.notify], [], [], 10)[0], f"{self.phase} gate did not enter"
                assert os.read(self.notify, 1) == self.phase[:1].encode(), self.phase

            def go(self):
                if self.release is not None:
                    try:
                        os.write(self.release, b"G")
                    except BrokenPipeError:
                        pass
                    os.close(self.release)
                    self.release = None

            def result(self, ok=True):
                stdout, stderr = self.process.communicate(timeout=15)
                assert self.process.returncode == (0 if ok else 1), (stdout, stderr)
                value = json.loads(stdout)
                observe(value, "held/" + self.phase)
                return value

        @contextmanager
        def held(phase):
            notify_read, notify_write = os.pipe()
            release_read, release_write = os.pipe()
            child_env = wrapped({"FREEJ_TEST_INDEX_GATE": phase, "FREEJ_TEST_INDEX_NOTIFY": str(notify_write),
                                 "FREEJ_TEST_INDEX_RELEASE": str(release_read)})
            process = subprocess.Popen([str(driver), "project", str(project)], env=child_env,
                                       pass_fds=(notify_write, release_read), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            processes.append(process)
            os.close(notify_write)
            os.close(release_read)
            owner = Held(process, notify_read, release_write, phase)
            try:
                owner.entered()
                yield owner
            finally:
                owner.go()
                try:
                    process.communicate(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.communicate(timeout=5)
                os.close(notify_read)
                assert process.poll() is not None, "held child did not settle"

        # A rewrite during real scan consumption must never become a valid hit.
        for phase in ("decode", "fsync"):
            entry.unlink(missing_ok=True)
            before = first.stat()
            with held(phase) as writer:
                if phase == "fsync":
                    assert list(entry.parent.glob(".freej-video-index-*")), "pending entry not fully staged"
                assert not entry.exists()
                first.write_bytes(other_bytes)
                os.utime(first, ns=(before.st_atime_ns, before.st_mtime_ns))
                writer.go()
                failed = writer.result(ok=False)
                assert failed["code"] == "changed_review_input" and "reopen" in failed["message"], failed
                if phase == "decode":
                    assert failed["stats"]["scan_frames"] >= 4, failed
            assert not entry.exists() and not list(entry.parent.glob(".freej-video-index-*"))
            first.write_bytes(source_bytes)
            recovered = call()
            oracle(recovered)
            assert recovered["stats"]["disk_hits"] == 0 and recovered["stats"]["scan_frames"] == 30
            passed(f"same-size restored-mtime rewrite at {phase} rejects candidate; no mixed entry; released child settles and next load scans")

        entry.unlink()
        with held("fsync") as one, held("fsync") as two:
            assert not entry.exists() and len(list(entry.parent.glob(".freej-video-index-*"))) == 2
            two.go()
            second = two.result()
            oracle(second)
            reader = call()
            oracle(reader)
            assert reader["stats"]["disk_hits"] == 1 and reader["stats"]["scan_frames"] == 0
            one.go()
            oracle(one.result())
        assert entry.read_bytes() == encoded
        assert not list(entry.parent.glob(".freej-video-index-*"))
        passed("two coordinated writers stage unique files; reader sees complete atomic publication; all gates released and children settled")

        entry.unlink()
        with held("rename") as interrupted:
            assert not entry.exists() and len(list(entry.parent.glob(".freej-video-index-*"))) == 1
            interrupted.process.terminate()
            interrupted.process.communicate(timeout=5)
            assert interrupted.process.returncode == -15
        assert not entry.exists()
        recovery = call()
        oracle(recovery)
        assert recovery["stats"]["scan_frames"] == 30 and recovery["stats"]["published"] == 1
        assert entry.read_bytes() == encoded
        passed("writer interrupted before rename exposes no entry; orphan temporary ignored; next process scans and publishes valid result")
        assert all(process.poll() is not None for process in processes)
        passed("concurrency harness cleanup: zero held or running owned processes")
    print(f"{cases} video index publication cases passed")


if __name__ == "__main__":
    main()
