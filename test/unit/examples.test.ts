import { testCommand } from './run.js';

testCommand('matches the known failures for pinned Zsh scripts', ['script/parse-examples', '--check'], 1_800_000);
