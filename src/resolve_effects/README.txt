RESOLVE EFFECTS
Magic Face, Capt Captions and Voice Isolator as effects inside DaVinci Resolve
(free or Studio).

INSTALL (once)
1. Keep this folder next to the "Magic Face", "Voice Isolator" and
   "Capt Captions" folders.
2. Double-click "Install Resolve effects.bat" and say Yes when Windows asks.
3. Close DaVinci Resolve if it is open, then start it again.
Magic Face and Capt Captions are picture effects. They are in the Effects
panel: Open FX > Companion Apps. Drag one onto a clip, then open the
Inspector > Effects tab (Edit page) or the Effects settings (Color page) to
see its controls.
Voice Isolator is a sound effect. It is in the Effects panel: Audio FX >
VST Effects. Drag it onto the clip's sound. If it is not listed, open
DaVinci Resolve > Preferences > Audio Plugins, tick Voice Isolator, save,
and restart Resolve.

If you move or rename the app folders, run the install again.
The effects need the three app folders to stay on this computer. They do the
AI work in the background and close by themselves when you stop using them.

MAGIC FACE
1. Show: leave on "Set up".
2. Move "Target left / right" and "Target up / down" until the target sits on
   the face or thing you want. (With the viewer's Open FX Overlay turned on
   you can click it in the viewer instead.)
3. Press "Find subject here". It lights up pink. If only part lights up,
   set "How much to select" to More. If too much lights up, set it to Less.
4. Press "Follow through the clip" and wait for it to finish.
   A green target means the frame is ready. Yellow means not followed yet.
   Red means it lost the subject: put the target on it again on that frame
   and press "Find subject here", then "Follow through the clip".
5. Set Show to what you want: Blur the subject, Cut out the subject
   (see-through background), or Black and white matte.
"Affect everything except the subject" flips it, for example to blur the
background and keep the face sharp.
Export only after Show is no longer on "Set up".

CAPT CAPTIONS
1. Press "Write captions for this clip" and wait.
   Resolve does not tell an effect which file a clip came from, so the effect
   works it out: it compares the clip's picture with the video files in your
   open project, picks the one that matches, listens to it and writes the
   captions. It also works out where a trimmed clip starts in its file.
2. Pick colors, font, size and height.
   Colors: choose a ready-made pair, or click "Spoken word color" (or "Other
   words color") to open Resolve's color picker and choose your own.
   Font: Poppins, Anton, Montserrat, Bebas Neue, Oswald, Roboto, Open Sans,
   Lato, Impact or Arial, each with Bold and Italic.
If it picks the wrong file, cannot tell, or the clip is sound-only, press
"Choose the file myself" and pick the file. Save the project first if you
only just imported the clip. If the words are early or late, use "Move
captions earlier or later".
To fix a wrong word: open the Capt Captions app, listen to the same file
there, correct the words, then press "Use captions from the Capt Captions
app" in the effect.
"Captions only" hides the picture so the captions can sit on their own
track above your video.

VOICE ISOLATOR
Removing music and game sound is too heavy to do live, so the effect cleans
the clip's whole file once and then plays the cleaned voice in step with the
clip.
1. Drag Voice Isolator onto the clip's sound. Its window opens.
2. Choose the clip's video or sound file with Browse.
3. Pick what to remove, then press "Clean this file" and wait. About 20
   seconds for a 1 minute clip with a graphics card.
4. Press play. The effect finds which part of the file is playing by itself,
   so trimming or moving the clip is fine. The first time it plays, the first
   second may be the original sound while it finds its place. After that it
   remembers. Play the clip once before you export.
"How much to clean" mixes the original back in. 100% is voice only.
Use one Voice Isolator per clip. On a whole track with clips from several
files it only knows the one file you chose.

REMOVE
Double-click "Remove Resolve effects.bat". The apps are not touched.
Saved tracking and cleaned sound are kept in %LOCALAPPDATA%\MagicFace\fx
and can be deleted.

Original code, MIT License. See LICENSES.txt.
