# Translating Omni360

Each language is one text file here, named by its code: `fr.txt`, `de.txt`, `pt-br.txt`. Any language whose file is in this folder when Omni360 is built ships inside the XEX.

## Starting a language

1. Copy `TEMPLATE.txt` to `<code>.txt`.
2. Change the `@name` line to the language's name in that language, such as `@name = Français`. This is what the Settings list shows.
3. Set `@flag` to the flag shown beside it: `br`, `de`, `dk`, `es`, `fr`, `gb`, `hu`, `it`, `jp`, `kr`, `mx`, `nl`, `pl`, `pt`, `ru`, `se`, `tr`, `cn`, `tw`, `us`, `ca`, `ar` (Arabic's: the letter ع on green, as no one country's flag stands for it) or `ku` (Kurdistan's, for Kurdish Sorani). If yours isn't there, ask in your pull request, and it can be added to `tools/make_flags.py`.
4. Add `@clock = 24` if people who speak your language usually read the time as 21:41 rather than 9:41 PM. Without it the clock is 12-hour. Anyone can still change it under Settings → System → 24-hour clock.
5. Add `@contributor = <your name or handle>`. Settings shows it beside the language, the way Aurora credits its translators.
6. Translate the text after each `=`. Leave the key before the `=` exactly as it is.

You don't have to finish before trying it. Any line you delete or leave blank is shown in English.

## Machine-translated languages

Some languages started as machine translations so Omni360 didn't launch with English only. Their files have `@machine = yes`, and Settings marks them "Machine translated". If you speak one of them, corrections are very welcome. Once someone has gone through the whole file, remove `@machine = yes` and add your `@contributor` line.

## The rules

- Save the file as UTF-8.
- `{1}`, `{2}`, `{3}` and `{4}` are filled in by Omni360, with things like a game's name, a number or a size. Keep every one the English line has, and add none. You can move them around if your grammar needs a different order. If a line's placeholders don't match the English, Omni360 shows that line in English and says so in the log.
- `\n` is a line break.
- Lines starting with `#` are comments.
- Some strings come in pairs, for one and for more than one, such as `COUNT_GAME` and `COUNT_GAMES`. If your language has more plural forms than that, write them all in the "more than one" line, separated by ` | `, and add an `@plural` line saying which rule picks among them:
  - `@plural = ru` (Russian, Ukrainian): three forms - for 1, 21, 31...; for 2-4, 22-24...; for 5-20, 25-30... - as in `COUNT_GAMES = {1} игра | {1} игры | {1} игр`.
  - `@plural = pl` (Polish): the same, but the first form is for 1 alone.
  - `@plural = ar` (Arabic): six forms - for 0; 1; 2; 3-10, 103-110...; 11-99, 111-199...; and the rest (100-102, 200-202...) - as in `COUNT_GAMES = لا توجد ألعاب | لعبة واحدة | لعبتان | {1} ألعاب | {1} لعبة | {1} لعبة`.
  - With no `@plural`, a line with two forms uses the first for 1 and the second for everything else.

  Any line with a number in it can have forms this way, not only the pairs. The number is the first placeholder that's filled with a whole number.
- A language written in Cyrillic adds `@script = cyrillic`. Omni360 then draws in Open Sans, the one built-in typeface with those letters, whatever font the theme picks.
- Simplified Chinese (`zh-cn.txt`) has `@script = chinese`, and is drawn in Noto Sans SC. To keep the XEX small, Omni360 carries only the characters the file uses, so a character added to it shows as nothing until the font is cut again: run `python tools/make_cjk_font.py <NotoSansSC[wght].ttf from github.com/google/fonts>`, then `python tools/make_font_data.py`. Text in Chinese or Cyrillic is drawn in a font that has its letters whatever the language, so 简体中文 and Русский both show on the language list.
- Arabic (`ar.txt`) has `@script = arabic`, and is drawn in Noto Sans Arabic, which has Latin letters too. The console's text drawing doesn't join Arabic letters or write right to left, so Omni360 does both itself as it draws each line (`src/ArabicText.cpp`): write the text in its ordinary order, as you'd type it. Leave out harakat (vowel marks), which the console can't place over the letters. Before a Latin word or a `{1}`, join ل، ب or ك to it with a tatweel: `لـ Xbox`. Kurdish Sorani's and Persian's own letters (پ چ ژ ڤ ک گ ی ھ ۆ ڕ ڵ ێ ە) join too, so a language in either can use `@script = arabic` as well. A letter past those still shows, but unjoined: `tools/make_arabic_font.py`'s `EXTRA_LETTERS` lists the ones the font has forms for. The font is made by `python tools/make_arabic_font.py <folder>` from Noto's files (the script says which), then `python tools/make_font_data.py`. While Omni360 is in Arabic, each line reads right to left, but the screens are still laid out left to right.
- Keep labels about as short as the English. Button and menu labels have little room, and long text gets cut off with "...".

## Trying it on the console

Put the file in a `Languages` folder beside Omni360's XEX, for example `Hdd1:\Apps\Omni360\Languages\fr.txt`, and pick it under **Settings → System → Language**. A file copied there while Omni360 is running shows after **Look for new language files**, at the end of that list; choose that again after editing yours too, to read it again. `DebugInfo.txt` lists any lines that were left in English, and why.

## Checking it on a PC

```
python tools/make_languages.py --check fr
```

This lists the missing lines, any whose placeholders don't match, and any keys Omni360 doesn't have. A key Omni360 doesn't have is usually one that was renamed after you copied the template.

## For maintainers

- After adding or changing strings in `src/Strings.def`, run `python tools/make_languages.py --template` so translators have the new lines, then `python tools/make_en_ca.py` so English (Canada) picks them up too. That file is generated, so edit the script, not the file.
- Edit Home's text is still written in English in the code, and is looked up by that English (`TrEnglish`) in the `EH_` lines at the end of `src/Strings.def`. Change a label in the code and its `EH_` line must change to match, or that label shows in English in every language.
- Before a release, bring every language up to date, the ones people translated as well as the machine-translated ones. `python tools/make_languages.py --todo` lists their new lines and the ones whose English changed since they were translated. When you fill in lines for a language someone translated, tell them, so they can check the wording. Then `--merge` takes the translations back. `RELEASING.md` (step 1b) has the steps.
- Before a release build, run `python tools/make_languages.py` to compile this folder into `src/LanguagePacks.h`. It warns about any language that's behind.
- `python tools/make_languages.py --pseudo` writes a fake language to `Languages/pseudo/xx.txt`: English with accents, stretched by a third, and in brackets. Copy it to the console's `Languages` folder and pick it. Any text without accents is still hardcoded, and any text whose closing `]` is cut off needs more room.
