# 4DSExtender
ASI plugin which extends the LS3D Engine's skinned character capabilities.

Made this out of sheer frustration (and boredom no less) due to limits with how the LS3D Engine works with skinned characters.

<br clear="all">

<div align="center">

<img src="screenshots/16-4ds-ext-comparison.png" alt="Comparison screenshot with a Snow White mod">

*Comparison between a high poly character rigged with just two weights per vertex and one with 4DSExtender.*

</div>

Further technical details can be found in DOCS.md, but the basic gist of this is that vanilla LS3D is not only limited to accepting just two weights per vertex, but those weights have to be from a parent-child relationship e.g. a blend between thigh and calf bones and not between a left and right thigh like in the case of skirt fabric. This mod bypasses those limits through an extended payload in the 4DS file where those extra values are stored and read by the game.

As a bonus I have also added an experimental enhanced shadow map feature where the game should now use the real object geometry rather than a simplified proxy mesh. See Instructions below for details. This will however incur some performance penalty compared to the vanilla solution; running the game with a wrapper like DXVK should alleviate these performance issues (which tbh you should for an old game anyway). A demo video of the feature can be found [here](https://youtu.be/Z5rj9NID5dE).

## Instructions
To install, just copy ``four_weights.asi`` to your game's installation folder and make sure that you also have an ASI loader such as [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases).

Logging is optional: copy ``four_weights.ini`` next to the ``.asi`` and set ``writelog = 0`` under ``[4DSEnhancer]`` to stop the mod writing ``four_weights.log``. Leave the file out and the log is written as before. The setting is read when the game starts.

The same `.ini` also carries the optional shadow maps for characters and cars (`[Shadows] enabled`, `resolution`, `characters`, `vehicles`). With `enabled=1` the shadow of a dynamic object is drawn from its real geometry with D3D8 instead of the stock `.6ds` proxy mesh; with `enabled=0` the engine's own shadows are used and nothing is hooked. See DOCS.md for the details.

For developers, you can build the mod using the [Zig compiler](https://ziglang.org) through build_zig.bat or the equivalent MSVC build.bat script.

And for modders, you can use [my fork of](https://github.com/huckleberrypie/MafiaBlenderToolkit/) [Richard01_CZ's Mafia Blender Toolkit](https://github.com/Richard01CZ/MafiaBlenderToolkit). You'll need to tick the "Extended Skin Weights (addon)" option in 4DS Object Properties for the enhancements to work. Rig your model as usual, select all vertex weights, normalise then limit them to 4 vertices, and don't forget to tick said option for it to be applied on export.

## Special thanks
Shoutouts to Richard01_CZ for letting me fork his toolkit and use it as a reference for the mod, as well as to Marvisak whose source code reconstruction of ''Mafia'' was highly invaluable.

## Legal and AI disclosure crap
Not affiliated with or endorsed by Illusion Softworks, Take 2 Interactive or 2K.

This mod was made using the Freebuff AI service. I know and I am **fully aware** of the ethical and social implications of artificial intelligence, but believe me when I say that I do honestly feel leery about it knowing how disruptive this AI boom is. Using AI to assist in tedious tasks and applications is fair game imo, such as when the Beatles finally released their swan song single ["Now and Then"](https://www.youtube.com/watch?v=AW55J2zE3N4) after decades of languishment as the original Lennon vocals were deemed unsalvageable due to mains noise until it was finally restored using deep learning algorithms. The real problem here would be the likes of Sam Altman being so anal about shoving AI this and AI that down our throats to the point where fast-food orders and customer service hotlines are served by flaky AI bots instead of real agents, as well as the ethics of having a Simone-esque algorithm steal jobs out of actors wanting to pursue a career in entertainment and of course the Skynet-esque fears with agents going rogue and royally screwing people over. /*rant over*/
