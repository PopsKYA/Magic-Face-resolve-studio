RESOLVE EFFECTS
Magic Face and Capt Captions as effects inside DaVinci Resolve (free or Studio).

INSTALL (once)
1. Keep this folder next to the "Magic Face" and "Capt Captions" folders.
2. Double-click "Install Resolve effects.bat" and say Yes when Windows asks.
3. Close DaVinci Resolve if it is open, then start it again.
The effects are in the Effects panel: Open FX > Companion Apps.
Drag one onto a clip, then open the Inspector > Effects tab (Edit page) or
the Effects settings (Color page) to see its controls.

If you move or rename the app folders, run the install again.
The effects need the two app folders to stay on this computer. They do the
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
Resolve effects are not given the sound of a clip, so the effect listens to
the file instead.
1. In "Video or sound file to listen to", choose the clip's file.
2. Press "Listen and write captions" and wait.
3. Pick colors, font, size and height.
The captions follow the clip's own time. If you trimmed the start of the
clip, or the words are early or late, use "Move captions earlier or later".
To fix a wrong word: open the Capt Captions app, listen to the same file
there, correct the words, then press "Use captions from the Capt Captions
app" in the effect.
"Captions only" hides the picture so the captions can sit on their own
track above your video.

VOICE ISOLATOR
There is no Voice Isolator effect. Open FX effects are picture-only in
Resolve. Use the Voice Isolator app and bring the cleaned sound back in.

REMOVE
Double-click "Remove Resolve effects.bat". The apps are not touched.
Saved tracking is kept in %LOCALAPPDATA%\MagicFace\fx and can be deleted.

Original code, MIT License. See LICENSES.txt.
