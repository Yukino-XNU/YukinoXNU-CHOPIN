import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location("read_log", Path(__file__).parents[1] / "read-log.py")
log = importlib.util.module_from_spec(spec)
spec.loader.exec_module(log)


def record(text=b"hello\n", dropped=0, capacity=4096):
    return log.HEADER.pack(log.MAGIC, 1, 32, capacity, len(text), dropped) + text.ljust(capacity, b"\0")


class LogTest(unittest.TestCase):
    def test_embedded(self):
        value = log.decode(b"prefix" + record(dropped=4) + b"suffix")
        self.assertEqual(value["offset"], 6)
        self.assertEqual(value["text"], "hello\n")
        self.assertEqual(value["dropped"], 4)

    def test_truncated_and_length(self):
        for data in (record()[:-1], log.HEADER.pack(log.MAGIC, 1, 32, 4096, 4097, 0) + bytes(4096)):
            with self.assertRaises(ValueError): log.decode(data)

    def test_ambiguous_or_absent(self):
        for data in (b"", record() + record(), log.HEADER.pack(log.MAGIC, 2, 32, 4096, 0, 0) + bytes(4096)):
            with self.assertRaises(ValueError): log.decode(data)

    def test_debug_capacity(self):
        self.assertEqual(log.decode(record(capacity=16384))["text"], "hello\n")
        with self.assertRaises(ValueError): log.decode(record(capacity=8192))

    def test_control_bytes(self):
        with self.assertRaises(ValueError): log.decode(record(b"\x1b[2J"))


if __name__ == "__main__":
    unittest.main()
