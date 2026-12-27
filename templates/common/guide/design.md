# Gameplay and art

Read this from start to end before making a new game, or when the player says "it isn't fun" or "it looks AI-made".

**One sentence about what they want to play is enough.** You decide what the player leaves open: the gameplay, the name, how long a run takes. You suggest the art. Before you start, say in a few sentences what you are going to make; about three art styles that suit this game, each with one sentence on what it looks like and why it fits; and which one you will start with. These are only suggestions: start right after saying them, without waiting for an answer. If the player picks another one, switch, at any time.

**The first thing you hand to the player is a finished-looking version they can play.** Do not come to them with colored blocks or half-made versions.

## 1. Gameplay

Before writing code, answer these in your own words. If you can't, choose another idea:

- **What does the player decide every few seconds?** At least two choices must make sense, each with its price: grab the bonus or dodge first, use it now or save up, the short way or the safe way. "See an obstacle, dodge it" is not a decision.
- **Why play another run?** After losing, they know which move was wrong and can see how close they were.
- **What is different in the second run?** Another approach, another combination or another situation, not just bigger numbers.
- **Can the rules be told in one sentence?** Nobody reads instructions on a handheld. They must understand before they lose for the first time.

If the player only gave a theme, think of two or three very different ideas and make the one you are most sure is fun. Remember the others in case they don't like it.

Get the gameplay running first, try it yourself with test scripts and screenshots, and draw once it feels right. This step is yours alone; no need to show it. Just before drawing, check whether the player has replied: if they picked another style, draw that; if they said they want to choose, wait for them.

The usual tricks are not enough on their own: three lives, combo multipliers, collectibles, ever faster speed, a row of achievements. They only amplify something that is already fun.

## 2. Feel and difficulty

- **Restart at once**: no more than 1 second from losing to playing again, with the same button. The results screen can be skipped with a button.
- **Fair rules**: the same input gives the same result. Danger can be seen coming, with enough time to react. Never make the player lose to something that appears out of nowhere.
- **Be forgiving**: a press a few frames early or late still counts (`guide/kit.md` has this ready-made), and collision boxes are a little smaller than the picture.
- **Every action gets a response**: picture and sound in the same frame, and the more it matters, the bigger the response.
- **Set the difficulty for someone playing for the first time.** A real person needs at least 250 ms from seeing something to pressing a button, does not know what comes next and has not learned the buttons yet. When you simulate a beginner in code, use that reaction time and let it see only what is already on the screen: a program that knows what is coming is not a beginner, however "slow" its hands are. Simulation only finds obvious problems; what counts is how long the player lasts.
- The most interesting part must appear in the first run. Don't keep it for later.

## 3. Art

### Choose for this game

If the player named a style, use it. If not, suggest about three that differ a lot. Look at three things: how far away the camera is and how large things are; how fast the game is (the faster, the clearer the outlines and the calmer the background); and the mood. These are examples, not a menu. If something else fits better, use that:

| Style | Suits | What makes it work |
|---|---|---|
| HD, hand-drawn | Large characters with movement and expression: platformers, adventures, fighting | Like a page of a picture book. Get the shapes right first; lines vary in weight, or there are none; shadows are a solid dark color, not a gradient |
| HD, flat color | Fast games: shooters, racing, dodging | Large areas, little detail; your side, the enemy and the bullets each own a color; the background keeps to two or three levels of brightness |
| Pixel art | Many small things, moving on a grid, the feel of old arcade games | Everything uses the same pixel size; the total number of colors is fixed (16 to 32); every frame is drawn by hand, nothing is rotated or scaled |
| 2.5D pixel | Fixed camera looking down at an angle, one screen per level: tower defense, tactics, small puzzle rooms | Pixel characters standing in a 3D scene with lighting and soft shadows. Render the scene, lights and shadows to images with a script first; the game only draws images. It takes longer than the other styles, so tell the player beforehand |
| Paper cutout, printmaking | Stories, strong mood, card games | Cutouts have no outlines and work with layers of color and offset shadows; prints use two or three colors, thick black shapes and uneven edges |
| Pen and paper, instruction manual | Puzzles, mechanisms, games with interesting rules | Lines with varying pressure, a single background color, and the labels are the interface |
| Real objects | Board and card games, matching games, jigsaws | Wood, cloth, tin, porcelain: choose one material, with wear and seams where they would really be |

Start with the one that suits the game best, except pixel art and 2.5D pixel: suggest those when they fit, but use them only if the player chooses them. Their project settings are different, see `guide/screens.md`. Say "2.5D pixel" to the player, not "HD-2D" (another company's trademark).

### Make the subject specific

Not "a cat" but "the tabby with half an ear missing that lives under the fish stall". Look for it in what the player said, and where they said nothing, decide on something specific yourself. AI reaches for the following most often; don't use them unless the player asked: orange cats, Shiba Inus, little robots, astronauts, a city under a full moon, neon streets, night markets with red lanterns, glowing crystals, floating islands, mushroom forests.

### Color

The styles above are suggestions. Follow this section and the next one by default, unless the style itself works differently (prints, for example, have no shading).

- **Take the colors from one real thing**: an old postage stamp, a tin can, a dock at four on a rainy afternoon. Take 4 to 6 colors and be able to say where each comes from.
- **The base color is calm and covers more than half.** The brightest, most vivid colors belong only to the hero, the goal and danger.
- **Separate by brightness first, then by hue**: take the color out of a screenshot, and the hero, the enemies and the places to stand can still be told apart.
- **Decide on the time and the weather first, and light has a source**: for every bright spot you can point at what lights it.

### Drawing

- **Check the silhouette first**: filled in black, you can still tell what it is and which way it faces.
- **Build things the way they really are**: how limbs connect, where the parts of a machine are. Find out before drawing; don't pile up circles and rectangles from memory.
- **Everything follows one set of rules**: line weight, direction of light, amount of detail. The interface and the title too.
- **Put things in the scene that would really be there**, dense here and sparse there, not decoration scattered evenly.
- **The picture is alive even when nobody touches the buttons**: at least two things are moving.

Draw images with code, or write scripts that render PNGs. You can also use existing assets whose license allows commercial use and changes (CC0, for example). Record the source and the license, and use one set by one author instead of mixing. If the player has their own drawings or photos, use those first: a photo of a doodle on paper works, and nothing looks more like them.

### No AI look

These are requirements, not suggestions. Unless the player asks for them, avoid:

- orange against teal (an orange hero against a deep blue night sky counts), and skies fading from purple to orange;
- glow without a source, soft light, blurry blobs of light, bloom over the whole screen, vignettes;
- star-shaped explosions, a screen full of identical round particles;
- translucent glass cards, pill-shaped buttons, generic lists on a gradient;
- outlines of one weight plus two or three steps of flat shading plus rounded geometric shapes: the easiest way to draw with code, and if every game does it they all look the same.

**The title and the menus are part of the game.** Make the menu an object from this world (a steel plate, a notice, a page of an exercise book), not a system list floating over the picture. The selected item stands out, moves and makes a sound, and its width does not change.

**The cover** (how to make it: `guide/publish.md`): one hero and one thing happening, so that people want to play. Not a screenshot with a title on it.

## 4. Play it and look at it yourself before the player does

If any point fails, fix it first.

**Play**, always with test scripts. It counts only if you can state the result:

- One script plays from the start to losing and one from the start to winning (if the game has no win or loss, one full run).
- Simulate a beginner as described in section 2 for a few runs, and note how long they last and what kills them. If they die at once, or never, change the difficulty.
- Answer the questions of section 1 again for the game you made: is the player really deciding? Is there one approach that is always best, so that nothing else is worth trying?

**Look**: take a screenshot of the title, of the most intense moment and of the results, and go through them one by one:

- At a third of the width, you still find the hero, the enemies and the goal at a glance.
- With the name covered, you can still tell which game it is. If another hero color would turn it into a different game, draw it again.
- Nothing from "No AI look" is in it.
- No undrawn blocks are left, and the title is not in the system font.
- Someone who has never played knows from the first screen what to press.

Then open it for the player and say which buttons to use. Mention the style in passing: "This is …. It could also be … or …, if you like."

If they say it isn't fun, change the gameplay. Don't make up for it with more content, effects or graphics. If two or three rounds don't help, choose another idea.
