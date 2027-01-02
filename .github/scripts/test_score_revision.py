import unittest

from score_revision import revision_problems

GOOD = ('OS: Ubuntu 24.04, Arch.: x86_64, MeloPresto Score (64-bit), '
        'MuseScore engine: 4.7.8-1, revision: 44e937bd76')


class CopiedRevisionTest(unittest.TestCase):
    def test_release_text_passes(self):
        self.assertEqual(revision_problems(GOOD, '44e937bd76'), [])
        self.assertEqual(revision_problems(GOOD + '\n', '44e937bd76'), [])

    def test_planted_development_is_caught(self):
        planted = GOOD.replace('(64-bit)', '(64-bit) Development')
        self.assertIn('says "development"', revision_problems(planted, '44e937bd76'))

    def test_wrong_revision_is_caught(self):
        self.assertTrue(revision_problems(GOOD, 'e370c1714d'))

    def test_missing_revision_is_caught(self):
        self.assertTrue(revision_problems('not copied', '44e937bd76'))
        self.assertTrue(revision_problems('', '44e937bd76'))
        self.assertTrue(revision_problems('revision: ', '44e937bd76'))

    def test_empty_expectation_is_refused(self):
        self.assertTrue(revision_problems(GOOD, ''))


if __name__ == '__main__':
    unittest.main()
