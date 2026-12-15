import unittest

from ghost_probe import parse_ack


class AckTests(unittest.TestCase):
    def test_valid_ack(self):
        self.assertEqual(parse_ack(b"WG1 ACK 123 72 1"), (123, 72, True))
        self.assertEqual(parse_ack(b"WG1 ACK 0 0 0\n"), (0, 0, False))
        self.assertEqual(parse_ack(b"WG1 ACK 123 72 1 31 25"), (123, 72, True))
        self.assertEqual(parse_ack(b"WG1 ACK 123 72 1 31 25 3"), (123, 72, True))

    def test_invalid_ack(self):
        for data in (b"", b"WG1 PING", b"WG1 ACK -1 0 0", b"WG1 ACK 1 73 1",
                     b"WG1 ACK 1 0 2", b"WG1 ACK x 0 0", b"\xff"):
            with self.subTest(data=data):
                self.assertIsNone(parse_ack(data))


if __name__ == "__main__":
    unittest.main()
