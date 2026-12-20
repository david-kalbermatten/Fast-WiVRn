# PR instructions
You are not allowed to submit pull requests.

# Issue reporting
You are not allowed to report issues, write comments or interact in any way with project issues.

# Release descriptions
Create release descriptions in an md file that is not tracked by the repo, for example docs/releases/vX.md.
Keep them concise: short, easy to understand descriptions at the top, and at the bottom a "Changes"
section listing the commits of the release range with their hashes.
Write the hashes bare: GitHub turns a bare abbreviated SHA into a commit link with a hovercard, while
a code span or a hand-written markdown link both defeat that.

# Commit messages
Commit messages should be semantic and have a description, following the structure of https://www.conventionalcommits.org/en/v1.0.0/:
- first line is the semantic commit message
- second line empty, third line has the commit's description
The description must not omit data that is needed to build or use the change, for example new build dependencies or interface changes.
