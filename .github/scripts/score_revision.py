# Checks the text that About's copy-revision button puts on the clipboard.
# A release package must name its build revision and must not say "development".
import re


def revision_problems(copied, expected):
    """Returns what is wrong with the copied text; an empty list means it passes."""
    if not expected or not re.fullmatch(r'[0-9a-f]{7,40}', expected):
        return [f'the expected revision {expected!r} is not a commit hash']
    problems = []
    if 'development' in copied.lower():
        problems.append('says "development"')
    found = re.search(r'\brevision:[ \t]*([0-9a-f]*)', copied)
    if not found:
        problems.append('names no revision; the copy button did not put the text on the clipboard')
    elif not found.group(1).startswith(expected):
        problems.append(f'revision is {found.group(1)!r}, not {expected!r}')
    return problems
