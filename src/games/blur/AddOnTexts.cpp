// The texts in a new add-on for Blur. They are for the one who goes on working on it: what each file is for, and how it is changed. They fit
// every car. The .json files have one comment at the top, which says what each name is for and where the whole guide is.
// All of it is in Simplified Technical English (ASD-STE100): short sentences, one meaning for each word.

#include "AddOnTexts.hpp"

#include <algorithm>
#include <format>
#include <string_view>

namespace viewer::games::blur {

namespace {

constexpr std::string_view kReadme = R"({name}

This is an add-on car for Blur. 26Viewer made it from {origin}.
The plugin BlurAddOns puts it into the game.

{notes}
1. NECESSARY SOFTWARE

  BlurAddOns       The plugin that puts the car into the game. It is necessary for all players.
                   https://github.com/C6G3/BlurAddOns
  26Viewer         Shows and changes the tables, the pictures and the sounds of the car.
                   https://github.com/C6G3/26Viewer
  Blender          Changes the 3D model. Use it with the add-on for Blur.
                   https://github.com/C6G3/Blur-Model-Tools
  BlurScriptHook   Its download contains all plugins for doors, displays, scripts and cameras.
                   https://github.com/C6G3/BlurScriptHook

The guide "Make an add-on car" shows all steps with examples:
https://github.com/C6G3/BlurAddOns/blob/main/docs/MAKE-A-CAR.md


2. INSTALL THE CAR, SET IT TO OFF, GIVE IT TO OTHER PERSONS

  Install:         Put this folder into [game folder]\addons. Then start Blur.
  Set it to off:   Put the character _ at the start of the name of this folder.
  Give it to
  other persons:   In 26Viewer, click Tools > Addon Tools > Pack. This makes one .pak file from the folder.
                   Give the .pak file to the other person.


3. WHAT YOU CAN CHANGE

{files}
The .json files and the folders lua, animations and BlurCef are for the plugins. If you do not use them, you can delete them. The car then
has the same functions as a car of the game.


4. CHANGE A VALUE

The .bin and .loc files are tables. To change a value:

  1. In 26Viewer, press Ctrl+M. Edit Mode is then on.
  2. Double-click the table.
  3. Press Ctrl+F, and write the name of the value.
  4. Write the new value.
  5. Press Ctrl+S.
  6. Start Blur again, and look at the result.

CAUTION: BACK UP THIS FOLDER BEFORE YOU CHANGE IT. YOU CANNOT UNDO A CHANGE THAT YOU SAVED.

The numbers at the right are the lowest and the highest value in the cars of the game. Use values between them first.
Positions are in meters from the center of the car. vx is right, vy is up, and vz is forward. A negative number is left, down or back.

  In {key} handling.bin: how the car drives.
  In which sequence you change these values: https://github.com/C6G3/BlurAddOns/blob/main/docs/HANDLING.md
    mass                 The mass of the car, in kg.                                      660 to 2500
    limiterRPM           The maximum speed of the engine, in revolutions each minute.     4500 to 14000
    idleRPM              The speed of the engine when the car does not move.              800 to 2600
    yScale               In engineTorque_Rpm: the maximum torque of the engine, in Nm.    355 to 1550
    topGear              The number of gears.                                             3 to 7
    finalRatio           A larger number gives more acceleration and less maximum speed.  2.1 to 5
    transverseGripScale  How much the tires hold the car in a turn.                       0.97 to 1.2
    forwardsGripScale    How much the tires hold the car when it accelerates.             0.5 to 1.4
    springStiffness      How hard the springs are.                                        0.72 to 1.8
    rollStiffness        How much the body stays level in a turn.                         0.45 to 1.9
    rearBrakeForce       The force of the brakes at the rear.                             0.73 to 1.5
    handbrakeForce       The force of the handbrake.                                      0.55 to 1.45
    wheelBase            The distance between the front and rear axles, in meters.        2.3 to 3.58
    trackWidthFront, trackWidthRear    The distance between the left and right wheels.    1.2 to 2.08
    radius               The radius of the tires, in meters.                              0.32 to 0.48

  In {key}.bin: the menu
    class                The list in the showroom that contains the car. A is the fastest class.    A, B, C or D
    UiMaxSpeed           The maximum speed that the menu shows, in mph.                   145 to 246
    GameplayTopSpeed     The game gives a reward at this speed, in mph.                   145 to 246
    UiSpeed, UiAcceleration, UiStability, UiDifficulty    The bars in the menu.           1 to 10
    UiGrip, UiStrength                                    The bars in the menu.           1 to 5
    UiDrift                                               The bar in the menu.            0 to 5
  The bars and the speeds in this table do not change how the car drives. {key} handling.bin does that.

  In {key}.bin: the wheels, the driver and the exhausts
    wheelScaleFront, wheelScaleRear     The dimensions of the wheels.                     0.2 to 0.63
    wheelDepthFront, wheelDepthRear     How far the rims are from the center of the tire, in meters.    0.01 to 0.25
    DriverOffset             Moves the driver from the usual seat.
    SteeringWheelPosition    Where the hands of the driver are on the steering wheel. The driver is the start of this position.
    exhaustEmitters          One item for each exhaust pipe. Flames come out there when the engine makes a bang.
      exhaust                The name of the pipe: Left1, Left2, Right1 or Right2. Use each name only one time.
      position               The center of its opening, in meters from the center of the car: right, up, forward.
      direction              From the opening into the pipe: right, up, forward. 0 0 0 is a pipe that points straight to the rear.

  In {key}.bin: the hinges. Each hinge has the name VEH_RevoluteJointLimit.
    part                 The part that moves. These are the numbers of the parts:
                           d769ea63  left door      46a15fc0  bonnet (hood)     61cf34dc  front bumper
                           06057ef8  right door     6118aa5e  boot (trunk)      c0988278  rear bumper
    position, axis       A point on the hinge, and the direction of the hinge.
    lowJointLimit, highJointLimit    How many degrees the part moves after a crash.
  The plugin BlurTriggers opens the bonnet and the boot at the same hinges. For a door, write "hinge" into BlurTriggers.json.

  In {key}.bin: the camera behind the car. It has the name AmaxChaseParam.
    Distance             How far the camera is behind the center of the car, in meters.   4.2 to 6.1
    Height               How high the camera is above the center of the car, in meters.   1.3 to 3
    Tilt                 The angle of the camera, in degrees. A negative number: the camera looks down.    -13 to 0
    Fov                  How much the camera sees from bottom to top, in degrees.         65 to 75
  In Blender, the add-on Blur Model Tools calculates these numbers from a camera that you put behind your car.

  In {key} look.bin: the color and the glass
    colours              The color of the car: r, g and b, each from 0 to 1. The first color is for surfaces that point to you.
                         The last color is for surfaces that you see from the side. One color is sufficient.
                         If UICanReSpray in {key}.bin is true, a player can select a different color in the showroom.
    tint                 The color of the glass. partCode tells you which glass it is, for example Window or HeadLightCover.
    minAlpha, maxAlpha   How dark the glass is from the front, and from the side. 0 is fully clear.      0.1 to 1
    minReflectivity, maxReflectivity    How much the glass is a mirror: from the front, and from the side.    0.05 to 0.85

  In {key} flares.bin: the flares
    A flare is the star or the glow that you see around a lamp that is on. It does not put light on the road. Light on the road is a
    "cookie": BlurAddOns.json gives it to each lamp.
    There is one flare for each type of lamp, for example headLight and brakeLight. Each flare has one or more layers. The game gives
    these flares to the lamps that it knows, and the plugin BlurAddOns gives them to the other lamps.
    size                 The width and the height of a layer. They are the same on the screen at each distance.    0.005 to 2
    intensity            The brightness of a layer. With 0, you do not see the layer.     0.25 to 5

  In loc\{key}.loc: the names
    ADDON_MODEL_...      The name of the car in the menu.
    ADDON_MAKER_...      The name of its manufacturer.
    Each name has five lines: English (en), French (fr), German (de), Italian (it) and Spanish (es).


5. CHANGE THE PICTURES

{key}.bpr in ui\data contains the pictures for the menus:

  the car              512 x 512 pixels
  the logo             256 x 128 pixels

  1. In 26Viewer, double-click {key}.bpr.
  2. Select a picture, and click Replace.
  3. Select a .png file with the same dimensions.

Tools > Addon Tools > Showroom can make the picture of the car from its 3D model.


6. CHANGE THE 3D MODEL

  1. In Blender, click File > Import > Blur model, and select models\vehicles\{key}.model.
  2. Change the car. Do not change the names of the parts. The game uses them to find doors, lamps and wheels.
  3. Click File > Export > Blur model, and save the file with the same name.

If you move the wheels in the 3D model, change wheelBase, trackWidthFront, trackWidthRear and radius in {key} handling.bin also.

These guides help you:

  A new 3D model for this car:         https://github.com/C6G3/Blur-Model-Tools/blob/main/docs/GO-KART.md
  The names of the parts:              https://github.com/C6G3/Blur-Model-Tools/blob/main/docs/PARTS.md
  Paint, glass, lamps and displays:    https://github.com/C6G3/Blur-Model-Tools/blob/main/docs/MATERIALS.md

LAMPS THAT THE GAME KNOWS. They operate without a plugin.

  e_HeadLight_Left, _Right                                       the headlights
  e_FogLight_...                                                 the fog lights
  e_RearLight_..., e_BrakeLight_..., e_ReverseLight_...          the tail lights, the brake lights and the reversing lights
  e_RunningLight_...                                             lamps that are always on

LAMPS THAT ONLY THE PLUGIN BLURADDONS KNOWS. Without the plugin, they stay dark. A car does not have to have these parts.

  e_LowBeam_Left, _Right                                         lamps that are on only with the low beam
  e_HighBeam_Left, _Right                                        lamps that are on only with the high beam
  e_SignalLight_FrontLeft, _FrontRight, _BackLeft, _BackRight    the indicators
  e_SignalLight_Left, _Right                                     the indicators in the mirrors
  e_HazardButton                                                 the button for the hazard lights. It is bright with them
  e_CabinLight_...                                               lamps in the cabin that a button or a script sets to on or off
  e_Siren_1 to e_Siren_12                                        the lamps of a siren
  e_Underglow_Front, _Back, _Left, _Right                        empties: where the light below the car is on the road
  e_HeadLight_Left_2, e_HeadLight_Left_3 ...                     more lamps at one position: put a number after the name

With the plugin, e_HeadLight_... is on with the low beam and with the high beam. If there are no indicators at the rear, the plugin uses
the brake lights. All lamps are made in the same way, with four UV maps: see the guide about lamps.

You can also give a part a name of your own, for example e_Needle_Speed. The game shows it, and the plugins can move it with a script or a
click. Without the plugins, it does not move.


7. ADD FUNCTIONS

  You want                                         Open this file or folder
  a different position to open the doors           BlurTriggers.json
  a button in the cabin                            BlurTriggers.json and lua
  a roof that opens                                BlurTriggers.json and animations
  a display that shows the speed                   BlurCef.json and BlurCef
  a different position for the eyes of the driver  BlurAdvancedCamera.json
  mirrors, and lamps in the cabin                  BlurAddOns.json
  the flare of a lamp, and its light on the road   BlurAddOns.json
  indicators, underglow, a horn and a siren        BlurAddOns.json
  a beacon or a fan that turns                     BlurAddOns.json
  a driver who uses paddles to change the gear     BlurAddOns.json
  values that scripts and pages use together       lua, BlurCef and BlurAddOns.json. See 8.

Open these files with a text editor. The top of each .json file describes its names, and shows you the guide with examples. Each
folder contains a README.txt with examples.

Horn, indicators, headlights, siren and underglow have keys in all cars: https://github.com/C6G3/BlurAddOns#keys


8. SHARED VALUES: electrics.values

electrics.values is one table with the values of the car. Scripts (Lua), web pages (HTML), .json files and plugins (C++) use the same table.

  electrics.values.kmh             reads a value: the speed in km/h
  electrics.values.boost = 0.8     writes a value. If there is no value with this name, this makes it.
  electrics.toggle("hazard")       sets the hazard lights to on when they are off, and to off when they are on

A script can write a value, and a page can show it. These lines are the same in Lua and in JavaScript.
A value can be a number, a text, true, false, a list or a table.

Some values of the plugin:
  speed, kmh, mph, revs, gear, throttle, brake, steering, handbrake, health, abs_active, tc_active, esc_active
Some switches. If you write true or false, the car changes:
  signal_left, signal_right, hazard, headlights, high_beams, fog_lights, taillights, underglow, siren, horn

All values, with examples: https://github.com/C6G3/BlurAddOns/blob/main/docs/SHARED-VALUES.md


9. USE FILES OF OTHER ADD-ONS

All add-ons can use the files of each other. You do not make a copy of a file.

  roof.cycle                  the animation in this add-on
  roadster/roof.cycle         the animation of the add-on "roadster"

The name of this add-on for the others is the name of its folder. To give it a permanent name, write it after "id" in BlurAddOns.json.

More data: https://github.com/C6G3/BlurAddOns/blob/main/docs/SHARED-FILES.md


10. IF SOMETHING IS INCORRECT

Open these files with a text editor. The plugins write them again each time the game starts.

  [game folder]\scripts\BlurAddOns.log         The car is not in the game, a part of it is missing, or BlurAddOns.json has an error. The
                                               log tells you the number of the line.
  [game folder]\scripts\BlurTriggers.log       A click does nothing.
  [game folder]\scripts\BlurScriptHook.log     A script has an error.
  [game folder]\scripts\BlurCef.log            A display stays empty.
)";

constexpr std::string_view kAddOns = R"(// The settings of this add-on for the plugin BlurAddOns. The plugin reads this file again when you save it.
// If a name is missing, the plugin uses its usual value. [game folder]\scripts\BlurAddOns.log shows errors.
// All names, with examples: https://github.com/C6G3/BlurAddOns/blob/main/docs/ADD-ON-SETTINGS.md
//
// addon
//   id             the permanent name of this add-on. Other add-ons use it to find these files. "": the name of the folder
//   share          true: the other players in your network see, feel and hear this car
//   stand_in       the car of the game that they see when they cannot get this car
// lights           one group for each type of lamp: headlights, low_beam, high_beam, fog_lights, tail_lights, brake_lights, reversing_lights, running_lights
//   flare          the glow around the lamp: true, false, or a group with picture, size, intensity, colour
//   cookie         the light of the lamp on the road: true, false, or a group with picture, size, intensity, reach, colour
//   indicators     also per_minute, step, dim, sounds, and one group for each position: front, rear, mirrors
//   underglow      the light below the car: colour, intensity, length, reach, picture, on
//   siren          sounds, volume, and patterns for its lamps
//   cabin          the lamps in the cabin: brightness, on, fade, cookie
//   lever          the sound when you set lights to on or off: sound, volume
// horn             sound: a .wav file in the folder "audio". volume: 0 to 1. with_siren: the sound while the siren is on
// turning_parts    parts that turn, for example a beacon: part, speed, axis, point, while
// mirrors          mirrors that show what is behind the car: texture, look, see, brightness
// driver
//   shift          how the driver changes the gear: "stick", "paddles", "paddles_reversed", "right_paddle", "left_paddle"
// values           the first values in electrics.values, for scripts and pages
{
    "addon": { "id": "", "share": true, "stand_in": "{standIn}" },
    "lights": {
        "indicators": { "per_minute": 90 }
    },
    "horn": { "sound": "horn.wav", "volume": 0.7 }
}
)";

constexpr std::string_view kCamera = R"(// The cameras of this car for the plugin BlurAdvancedCamera.
// All names, and how to find the numbers: https://github.com/C6G3/BlurAdvancedCamera/blob/main/docs/MODDING.md
//
// interior
//   eyes           the eyes of the driver, in meters from their usual position: [right, up, forward]
// far, close       the two cameras behind the car
//   distance       1 is the distance of the camera of the game
//   height         meters above the camera of the game
{
    "interior": { "eyes": [{eyes}] }
}
)";

constexpr std::string_view kTriggers = R"(// The triggers of this car for the plugin BlurTriggers: the points that you can click. The plugin reads this file again when you save it.
// Doors, bonnet, boot, windows and mirrors have a trigger in all cars. Write only what is different in this car.
// All names, with examples: https://github.com/C6G3/BlurTriggers/blob/main/docs/MODDING.md
//
// groups           values that more than one trigger uses. Each group has a name
// triggers         each trigger has a name, and these values:
//   group          the name of a group. The trigger gets all values of this group
//   part           the part that has the trigger. "Wing Top" is e_Wing_Top in the 3D model
//   point          the position: [right, up, forward], in meters from the center of the car. Or one for each view: "outside", "inside"
//   text           the text near the pointer
//   function       what a click does. "open" opens the part, or plays the clip. All other functions are in your script
//   release        the function that runs when you release the button
//   script         a script in the folder "lua"
//   clip           an animation in the folder "animations"
//   button, key    what you press: "left", "right", "middle", "wheel", or a key of the keyboard
//   more           more functions of the same trigger
//   view           "inside" or "outside": where you must be
//   reach          how near the pointer must be, in meters
//   hinge          the line around which the part turns: point, axis
//   bubble         the look of the text: colour, size
{
    "groups": {},
    "triggers": {}
}
)";

constexpr std::string_view kCef = R"(// The displays and the lamps of this car that show a web page, for the plugin BlurCef.
// If a name is missing, the plugin uses its usual value. [game folder]\scripts\BlurCef.log shows errors.
// All names, with examples: https://github.com/C6G3/BlurCEF/blob/main/docs/MODDING.md
//
// screens          each display has a name, and these values:
//   texture        the texture in the 3D model that shows the page
//   page           the web page in the folder "BlurCef"
//   size           the width and the height of the page, in pixels
//   rate           the pictures in one second. The maximum is 60
//   brightness     1 is as bright as the page
//   glow           when it is on: "engine", "lights" or "always"
//   script         a script in the folder "lua". The page can call its functions
//   place          "inside", or "outside" for a lamp on the outside of the car
{
    "screens": {}
}
)";

constexpr std::string_view kAudio = R"(THE SOUNDS OF THIS CAR

showroom.wav
  The engine in the showroom.{showroom}
  There are two ways to change it:

  1. 26Viewer makes a new one. Click Tools > Addon Tools > Showroom, and select this add-on. At "Made of", select an engine: that of
     this car, or of a different car. At "Rev", select the sound. Listen to it, and click Replace.
  2. Record your own sound. Put the .wav file here, and give it the name showroom.wav.

{engine}OTHER .WAV FILES

Put sounds for doors, buttons and motors into this folder. Your scripts use them with their names, for example:

  car.sound("horn.wav", "Bonnet")     plays the file at the position of the bonnet

BlurAddOns.json uses them for the horn, the siren and the indicators: "horn": { "sound": "my horn.wav" }

If a file has one of these names, it replaces the sound of the plugin BlurTriggers in this car:

  door open.wav       door close.wav      bonnet open.wav     bonnet close.wav
  boot open.wav       boot close.wav      window.wav          small motor.wav       click.wav

Use .wav files with 16 bits. In a local network, the other players hear only files with a maximum of 2 MB.
Other add-ons can use these files also: {name}/horn.wav is the file horn.wav of this add-on.
)";

constexpr std::string_view kAnimations = R"(THE ANIMATIONS OF THIS CAR

Put .cycle files into this folder. An animation moves the parts of the car, for example a roof that opens.
You make animations in Blender: https://github.com/C6G3/Blur-Model-Tools

Open a .cycle file in 26Viewer. You see its length, the parts that it moves, and the lines to use it.

PLAY AN ANIMATION WITH A CLICK

Write this line into BlurTriggers.json, into the group "triggers":

  "Roof": { "part": "Wing Top", "text": "Open roof | Close roof", "clip": "roof.cycle", "function": "open" },

  part       the part that you click. Its name in the 3D model is e_Wing_Top.
  text       the text near the pointer: when the roof is closed | when it is open
  clip       the file in this folder
  function   "open" plays the animation to its end. The subsequent click plays it back. This function is in the plugin
             BlurTriggers, thus a "script" is not necessary.

PLAY AN ANIMATION WITH A SCRIPT

  car.animate("roof.cycle", nil, 2.5, "roof motor.wav")

  "roof.cycle"       the animation
  nil                its end, or back to its start if it was played. Use 1 for its end and 0 for its start.
  2.5                the time in seconds
  "roof motor.wav"   the sound during the movement, from the folder "audio"

The plugins BlurTriggers 0.7 and BlurAddOns 0.18, or newer versions, are necessary.
)";

constexpr std::string_view kLua = R"(THE SCRIPTS OF THIS CAR

Put .lua files into this folder. The plugin BlurScriptHook runs them while you drive this car.
To set a script to off, put the character _ at the start of its name.

EXAMPLE: A button in the cabin plays a horn

Write this line into BlurTriggers.json, into the group "triggers":

  "Horn": { "point": [-0.35, 0.45, 0.6], "view": "inside", "reach": 0.05, "script": "buttons.lua", "function": "horn" }

  point       the position of the button, in meters from the center of the car: right, up, forward
  view        "inside": you can click the button only when you sit in the car
  reach       how near the pointer must be, in meters
  script      the file in this folder
  function    the function in this file

This is the file buttons.lua:

  function horn(part, event, amount, trigger)
      car.sound("horn.wav", "Bonnet", 0.8)
  end

  part        the part that has the trigger
  event       what you did: "left", "right", "middle", "wheel", "key" or "release"
  amount      how far you turned the mouse wheel
  trigger     the name of the trigger
  car.sound   plays a .wav file from the folder "audio". "Bonnet" is the position of the sound, and 0.8 is its volume.

EXAMPLE: A horn that operates while you hold the button

The trigger has a second function, which operates when you release the button:

  "Horn": { "point": [-0.35, 0.45, 0.6], "view": "inside", "reach": 0.05, "script": "buttons.lua", "function": "horn_on", "release": "horn_off" }

  function horn_on()
      electrics.values.horn = true
  end

  function horn_off()
      electrics.values.horn = false
  end

  electrics.values.horn        the horn of the car. true starts it, and false stops it.

FUNCTIONS THAT YOU CAN USE

  car.open("Door Left")        opens a part              car.animate("roof.cycle")    plays an animation
  car.close("Door Left")       closes a part             car.now()                    speed, gear, revolutions
  car.turn("Needle Speed", 90) turns a part              car.light("Reading")         sets e_CabinLight_Reading to on or off
  car.shift("Boot", 0, 0.1, 0) moves it 0.1 meters up    car.label("Horn", "Stop")    changes the text of a trigger
  on_key("F6", function)       runs a function when you press a key
  on_frame(function)           runs a function for each frame
  use("roadster/roof.lua")     gives you the functions of a script in a different add-on
  electrics.values.kmh          reads a value of the car. Pages and other scripts use the same values.
  electrics.values.boost = 0.8  writes a value. A page of this car can show it.
  electrics.toggle("hazard")    sets the hazard lights to on or off. "headlights", "underglow" and "siren" are also possible.

All functions, with examples: https://c6g3.github.io/BlurScriptHook/#helpers
Guide: https://github.com/C6G3/BlurScriptHook/blob/main/docs/MODDING.md

These scripts can see the race and change how the car drives. They cannot change menus, the profile, the network or files.

If a script does not run, press F8 in the game and type: scripts
)";

constexpr std::string_view kPages = R"(THE WEB PAGES OF THIS CAR

Put web pages (.html) into this folder, with all their files: .css, .js, pictures and fonts. The plugin BlurCef shows them on the
displays of the car. BlurCef.json tells the plugin which display shows which page.

EXAMPLE: dash.html shows the speed

  <div id="speed"></div>
  <script>
      BlurCef.on("car", car => {
          document.getElementById("speed").textContent = Math.round(car.speed * 3.6);
      });
  </script>

  BlurCef.on("car", ...)   runs this function each time the values of the car change
  car.speed                the speed in meters each second. Multiply it by 3.6 for km/h, or by 2.237 for mph.

The other values are: revs, revLimit, gear, throttle, brake, steering, g, engine, lights, highBeam, handbrake, onGround, place, heading.
All of them: https://c6g3.github.io/BlurScriptHook/#helpers
Guide: https://github.com/C6G3/BlurCEF/blob/main/docs/MODDING.md

EXAMPLE: a value from a script, and a warning light

  <div id="boost"></div>
  <div id="abs">ABS</div>
  <script>
      electrics.on("boost", value => {
          document.getElementById("boost").textContent = value.toFixed(1);
      });
      electrics.on("abs_active", isActive => {
          document.getElementById("abs").style.visibility = isActive ? "visible" : "hidden";
      });
  </script>

  electrics.on(name, ...)  runs this function each time the value changes. Scripts write the same values: electrics.values.boost = 0.8
  abs_active               a value of the plugin BlurAddOns: true while you brake and a wheel turns too slowly
All values: https://github.com/C6G3/BlurAddOns/blob/main/docs/SHARED-VALUES.md

A page has no internet connection. All its files must be in this folder.
)";

std::string filled(std::string_view text, const std::vector<std::pair<std::string_view, std::string>>& values)
{
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        bool found = false;
        for (const auto& [name, value] : values)
            if (text.substr(at).starts_with("{") && text.substr(at + 1).starts_with(name) && text.substr(at + 1 + name.size()).starts_with("}")) {
                out += value;
                at += name.size() + 2;
                found = true;
                break;
            }
        if (!found)
            out += text[at++];
    }
    return out;
}

/// The list of what is in the add-on, in two columns.
std::string listOfFiles(const std::string& key, bool hasOwnSounds)
{
    std::vector<std::pair<std::string, std::string_view>> files{
        {key + ".bin", "The class of the car, the bars and the speed in the menu, the wheels, the hinges and the exhausts."},
        {key + " handling.bin", "How the car drives: mass, engine, gears, tires and suspension."},
        {key + " look.bin", "The color of the car, and the properties of its glass."},
        {key + " flares.bin", "The star or the glow around its lamps."},
        {"loc\\" + key + ".loc", "The name of the car, and the name of its manufacturer."},
        {"ui\\data\\" + key + ".bpr", "The picture for the menus, and the logo of the manufacturer."},
        {"models\\vehicles\\" + key + ".model", "The 3D model."},
        {"models\\vehicles\\wheels\\" + key + ".model", "The 3D model of the rims."},
        {"audio", "Sounds."},
        {"animations", "Animations, for example a roof that opens."},
        {"lua", "Scripts."},
        {"BlurCef", "Web pages for the displays of the car."},
        {"", ""},
        {"BlurAddOns.json", "The name of this add-on, the local network, the lamps with their light, horn, siren, mirrors, and the driver."},
        {"BlurAdvancedCamera.json", "The position of the eyes of the driver."},
        {"BlurTriggers.json", "The points on the car that you can click."},
        {"BlurCef.json", "The displays that show a web page."}};
    if (hasOwnSounds)
        files.insert(files.begin() + 4, {{key + " sound.bin", "The sounds of the engine that this car has."},
                                         {key + " sound wiring.bin", "When the game plays each sound: engine speed, throttle and speed."}});
    std::size_t width = 0;
    for (const auto& [name, what] : files)
        width = std::max(width, name.size());
    std::string out;
    for (const auto& [name, what] : files)
        out += name.empty() ? "\n" : std::format("  {:<{}}  {}\n", name, width, what);
    return out;
}

std::string withLinesOfWindows(std::string_view text)
{
    std::string out;
    for (const char c : text)
        out += c == '\n' ? std::string("\r\n") : std::string(1, c);
    return out;
}

} // namespace

std::vector<std::pair<std::string, std::string>> addOnTexts(const AddOnCarFacts& car)
{
    std::string notes;
    for (const std::string& note : car.notes)
        notes += "- " + note + ".\n";
    std::string engine = car.hasOwnSounds ? "THE ENGINE IN A RACE\n\nThis folder also contains the sounds for a race:\n\n"
                                            "  .baf   the sounds\n  dat    when the game plays each sound\n  .wbl   the list of these files\n\n"
                                          : "";
    if (!car.engine.empty())
        engine += "THE ENGINE IN A RACE\n\nIn a race, this car has the sound of the engine " + car.engine
                  + ". Each copy of the game contains it.\nIt comes from the base model. For a different engine, make a new add-on from a car that has this engine.\n\n";
    const std::vector<std::pair<std::string_view, std::string>> values{
        {"name", car.name},
        {"key", car.key},
        {"origin", car.origin},
        {"standIn", car.standIn},
        {"files", listOfFiles(car.key, car.hasOwnSounds)},
        {"notes", notes.empty() ? "" : "IMPORTANT DATA ABOUT THIS CAR\n\n" + notes + "\n"},
        {"eyes", car.eyes.empty() ? "0, 0, 0" : car.eyes},
        {"showroom", car.rev.empty() ? "" : " This file was made from " + car.rev + "."},
        {"engine", filled(engine, {{"key", car.key}})},
    };
    std::vector<std::pair<std::string, std::string>> texts;
    for (const auto& [path, text] : std::initializer_list<std::pair<const char*, std::string_view>>{{"README.txt", kReadme},
                                                                                                   {"BlurAddOns.json", kAddOns},
                                                                                                   {"BlurAdvancedCamera.json", kCamera},
                                                                                                   {"BlurTriggers.json", kTriggers},
                                                                                                   {"BlurCef.json", kCef},
                                                                                                   {"audio/README.txt", kAudio},
                                                                                                   {"animations/README.txt", kAnimations},
                                                                                                   {"lua/README.txt", kLua},
                                                                                                   {"BlurCef/README.txt", kPages}})
        texts.emplace_back(path, withLinesOfWindows(filled(text, values)));
    return texts;
}

} // namespace viewer::games::blur
