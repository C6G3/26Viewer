// The texts in a new add-on for Blur. They are for the one who goes on working on it: what each file is for, how it is changed, and an
// example for what isn't there yet. They are in Simplified Technical English (ASD-STE100): short sentences, one meaning for each word.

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
                   https://github.com/C6G3/Blender-Blur-Import-export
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


3. THE FILES

{files}
If you do not use the .ini files and the folders lua, animations and BlurCef, you can delete them. The car then has the same functions
as a car of the game.


4. CHANGE A VALUE

The .bin and .loc files are tables. To change a value:

  1. In 26Viewer, press Ctrl+M. Edit Mode is then on.
  2. Double-click the table.
  3. Press Ctrl+F, and write the name of the value.
  4. Write the new value.
  5. Press Ctrl+S.
  6. Start Blur again, and look at the result.

CAUTION: BACK UP THIS FOLDER BEFORE YOU CHANGE IT. YOU CANNOT UNDO A CHANGE THAT YOU SAVED.

These are the most important values. The limits are the lowest and the highest value in the cars of the game.

  In {key} handling.bin:
    mass                 The mass of the car, in kg.                                      660 to 2500
    limiterRPM           The maximum speed of the engine, in revolutions each minute.     4500 to 14000
    idleRPM              The speed of the engine when the car does not move.              800 to 2600
    topGear              The number of gears.                                             3 to 7
    finalRatio           A larger number gives more acceleration and less maximum speed.  2.1 to 5
    transverseGripScale  How much the tires hold the car in a turn.                       0.97 to 1.2
    forwardsGripScale    How much the tires hold the car when it accelerates.             0.5 to 1.4
    springStiffness      How hard the springs are.                                        0.72 to 1.8
    rollStiffness        How much the body stays level in a turn.                         0.45 to 1.9
    rearBrakeForce       The force of the brakes at the rear.                             0.73 to 1.5
    handbrakeForce       The force of the handbrake.                                      0.55 to 1.45
    wheelBase            The distance between the front and rear axles, in meters.        2.3 to 3.58

  In {key}.bin:
    UiMaxSpeed           The maximum speed that the menu shows, in mph.                   145 to 246
    GameplayTopSpeed     The game gives a reward at this speed, in mph.                   145 to 246
    wheelScaleFront, wheelScaleRear                       The dimensions of the wheels.   0.2 to 0.63
    UiSpeed, UiAcceleration, UiStability, UiDifficulty    The bars in the menu.           1 to 10
    UiGrip, UiStrength                                    The bars in the menu.           1 to 5
    UiDrift                                               The bar in the menu.            0 to 5

The bars and the speeds in this table do not change how the car drives. {key} handling.bin does that.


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

If you move the wheels in the 3D model, change their positions in {key}.bin also.

The plugin BlurAddOns uses these names also. A car does not have to have these parts.

  e_SignalLight_FrontLeft, _FrontRight, _BackLeft, _BackRight    the indicators
  e_SignalLight_Left, _Right                                     the indicators in the mirrors
  e_HazardButton                                                 the button for the hazard lights. It is bright with them.
  e_Siren_1 to e_Siren_12                                        the lamps of a siren
  e_Underglow_Front, _Back, _Left, _Right                        empties: where the light below the car is on the road

If there are no indicators at the rear, the plugin uses the brake lights.


7. ADD FUNCTIONS

  You want                                         Open this file or folder
  a different position to open the doors           BlurTriggers.ini
  a button in the cabin                            BlurTriggers.ini and lua
  a roof that opens                                BlurTriggers.ini and animations
  a display that shows the speed                   BlurCef.ini and BlurCef
  a different position for the eyes of the driver  BlurAdvancedCamera.ini
  mirrors, and lights in the cabin                 BlurAddOns.ini
  indicators, underglow, a horn and a siren        BlurAddOns.ini
  values that scripts and pages use together       lua, BlurCef and BlurAddOns.ini. See 8.

Each of these files and folders contains an example. Lines with ; at their start are off.


8. SHARED VALUES: electrics.values

electrics.values is one table with the values of the car. Scripts (Lua), web pages (HTML), .ini files and plugins (C++) use the same table.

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
  chiron/roof.cycle           the animation of the add-on "chiron"

The name of this add-on for the others is the name of its folder. To give it a permanent name, write it into the line Id= of
BlurAddOns.ini.

More data: https://github.com/C6G3/BlurAddOns/blob/main/docs/SHARED-FILES.md


10. IF SOMETHING IS INCORRECT

Open these files with a text editor. The plugins write them again each time the game starts.

  [game folder]\scripts\BlurAddOns.log         The car is not in the game, or a part of it is missing.
  [game folder]\scripts\BlurTriggers.log       A click does nothing.
  [game folder]\scripts\BlurScriptHook.log     A script has an error.
  [game folder]\scripts\BlurCef.log            A display stays empty.
)";

constexpr std::string_view kAddOns = R"(; The settings of this add-on for the plugin BlurAddOns.
; The plugin ignores all lines with ; at their start.
; All lines that you can use: https://github.com/C6G3/BlurAddOns/blob/main/docs/ADD-ON-SETTINGS.md

; The permanent name of this add-on. Other add-ons use it to find your files, for example: chiron/roof.cycle
; If this line is empty, the name is the name of the folder or of the .pak file.
Id=

; In a local network, other players get this car from your PC.
; 1: they see, feel and hear your car. 0: they see the car in the line StandIn=.
Share=1
; The car of the game that they see when they cannot get your car.
StandIn={standIn}

; A mirror that shows what is behind the car. Give the glass of the mirror its own texture in the 3D model.
; Remove the ; from these lines, and write the name of the texture.
;
;[Mirror Left]
;Texture={key}_mirror_left
; Where the mirror looks, in degrees: right, up. 0 0 is directly to the rear.
;Look=-15 0
; How much you see in it, in degrees: width, height. A smaller number makes all items larger.
;See=17 12

; A lamp in the cabin that a script sets to on or off, for example: car.light("Reading")
;
;[Light Reading]
;Texture={key}_light
; How bright the lamp is. 1 is as bright as its texture.
;Brightness=4
; 1: the lamp is on at the start.
;On=0
; Where the lamp is, and where its light goes, in meters from the center of the car: right, up, forward.
;Point=0 0.75 0.27
;Towards=-0.4 0.05 0.22
; How far the light goes, in meters.
;Reach=1.3

; THE LIGHTS OUTSIDE, THE HORN AND THE SIREN
; They operate without a line in this file. The keys are:
;   , and .     indicators                   N           low beams, high beams, off
;   /           hazard lights                Alt+N       fog lights
;   H           horn                         Shift+N     underglow
;   Shift+H     siren
; Guide: https://github.com/C6G3/BlurAddOns/blob/main/docs/LIGHTS-AND-SIREN.md

; Two or more lamps at one position: put a number after the name of the part, for example e_HeadLight_Left_1 and e_HeadLight_Left_2.
; The game knows only the name without a number. The plugin uses all of them together.

; The high beams. All other parts e_FogLight_... are fog lights.
;
;[Headlights]
;High Beam=FogLight Left, FogLight Right

; Underglow: a light on the road below the car. Remove the ; from the first line, and the car has it.
;
;[Underglow]
; Paint: the color of the car. Or a color as on web pages, for example 00A8FF.
;Colour=Paint
; 1: the light is on at the start.
;On=0

; The lamps that are indicators, and their halo in meters. 0: there is no halo.
;
;[Indicators]
;Rear Left=BrakeLight Left
;Rear Right=BrakeLight Right
;Halo=0.25
; The time in seconds from one lamp to the next, if the lamps have numbers (e_SignalLight_FrontLeft_1, e_SignalLight_FrontLeft_2).
;Step=0.05

; Different sounds. Put the .wav files into the folder "audio".
;
;[Horn]
;Sound=my horn.wav
;[Siren]
;Sound=my siren.wav
; The lever of the lights. none: there is no sound. Tick= and Tock= in [Indicators] are the sounds of the indicators.
;[Switch]
;Sound=none

; A pattern for lamps while the siren is on. 1: they are bright. 0: they are dark.
;
;[Siren Left]
;Lamps=Siren 1, HeadLight Left
;Pattern=11001100
; How many digits of the pattern in one second.
;PerSecond=8
; The color of the halo.
;Colour=FF0000

; First values for electrics.values. Scripts and pages can read and write them. The names are your decision.
;
;[Values]
;theme=blue
)";

constexpr std::string_view kCamera = R"(; Where the cameras of the plugin BlurAdvancedCamera are in this car.
; Without this plugin, the game ignores this file.
; Guide: https://github.com/C6G3/BlurAdvancedCamera/blob/main/docs/MODDING.md
;
; To find the correct numbers:
;   1. Start a race with this car.
;   2. Press C until you see the camera that you want to move.
;   3. Hold C and the right mouse button, and move the mouse. Use the mouse wheel to move up and down.
;   4. Open [game folder]\scripts\BlurAdvancedCamera.ini. The numbers are below the name of this car.
;   5. Copy them into this file, and remove the ; from the line.
;
; When a player moves a camera, the numbers of the player are used.

[Car]
; The eyes of the driver, in meters from their usual position: right, up, forward.
{interior}
; The far camera and the near camera: the distance (1 is the camera of the game), and the height in meters.
;Far=1.6 0.15
;Close=0.74 0
)";

constexpr std::string_view kTriggers = R"(; The points on this car that you can click, for the plugin BlurTriggers. Such a point is a "trigger".
; Without this plugin, the game ignores this file.
; Guide with all lines: https://github.com/C6G3/BlurTriggers/blob/main/docs/MODDING.md
;
; Doors, bonnet (hood), boot (trunk), windows and mirrors have triggers without a line in this file. The 3D model must have them as parts.
; Write only what is different in this car.
;
; All positions are in meters from the center of the car: right, up, forward.
{triggers}
; EXAMPLE 1: A different position for the trigger of the left door.
;   Point         the position when you are not in the car
;   PointInside   the position when you sit in the car
; The other lines of this trigger are in [game folder]\scripts\BlurTriggers.ini, and they stay the same.
;
;[Trigger Left door]
;Point=-0.95 0.32 -0.17
;PointInside=-0.74 0.45 0.45

; EXAMPLE 2: A click opens the roof.
;   Part          the part of the 3D model that has the trigger. Its name in the model is e_Wing_Top.
;   Text          the text near the pointer: when the roof is closed | when it is open
;   Clip          the animation. It is in the folder "animations" of this add-on.
;   Function      what a click does. "open" is a function of the plugin: it plays the animation to its end,
;                 and the subsequent click plays it back. Because it is in the plugin, a line Script= is not necessary.
;
;[Trigger Roof]
;Part=Wing Top
;Text=Open roof | Close roof
;Clip=roof.cycle
;Function=open

; EXAMPLE 3: A button in the cabin runs a function that you write.
;   View          inside: you can click it only when you sit in the car
;   Reach         how near the pointer must be, in meters
;   Script        the script that contains the function. It is in the folder "lua" of this add-on.
;   Function      the name of your function in this script
;
;[Trigger Horn]
;Point=-0.35 0.45 0.60
;View=inside
;Reach=0.05
;Text=Horn
;Script=buttons.lua
;Function=horn
)";

constexpr std::string_view kCef = R"(; The displays of this car that show a web page, for the plugin BlurCef.
; Without this plugin, you see the texture of the 3D model on the display.
; Guide: https://github.com/C6G3/BlurCEF/blob/main/docs/MODDING.md
;
; To make a display:
;   1. In the 3D model, give the display a texture of its own.
;   2. Put the web page into the folder "BlurCef" of this add-on.
;   3. Remove the ; from the lines below, and write your names.

;[Screen Dashboard]
; The name of the texture. To see all textures of the car, open the .model file in 26Viewer and click Textures.
;Texture={key}_dashboard
; The web page.
;Page=dash.html
; The dimensions of the page in pixels, and the number of pictures each second (maximum: 60).
;Size=1024 1024
;Rate=30
; How bright the display is. 1 is as bright as the page.
;Brightness=1
; When the display is on: engine (the engine runs), lights (the lights are on) or always.
;Glow=engine
; A script in the folder "lua". The page can call its functions.
;Script=dash.lua
)";

constexpr std::string_view kAudio = R"(THE SOUNDS OF THIS CAR

showroom.wav
  The engine in the showroom.{showroom}
  To change it, put your own .wav file here and give it the same name.

{engine}OTHER .WAV FILES

Put sounds for doors, buttons and motors into this folder. BlurTriggers.ini and your scripts use them with their names, for example:

  car.sound("horn.wav")

If a file has one of these names, it replaces the sound of the plugin BlurTriggers in this car:

  door open.wav       door close.wav      bonnet open.wav     bonnet close.wav
  boot open.wav       boot close.wav      window.wav          small motor.wav       click.wav

Use .wav files with 16 bits. In a local network, the other players hear only files with a maximum of 2 MB.
Other add-ons can use these files also: {name}/horn.wav is the file horn.wav of this add-on.
)";

constexpr std::string_view kAnimations = R"(THE ANIMATIONS OF THIS CAR

Put .cycle files into this folder. An animation moves the parts of the car, for example a roof that opens.
You make animations in Blender: https://github.com/C6G3/Blender-Blur-Import-export

Open a .cycle file in 26Viewer. You see its length, the parts that it moves, and the lines to use it.

PLAY AN ANIMATION WITH A CLICK

Write these lines into BlurTriggers.ini:

  [Trigger Roof]
  Part=Wing Top
  Text=Open roof | Close roof
  Clip=roof.cycle
  Function=open

  Part       the part that you click. Its name in the 3D model is e_Wing_Top.
  Text       the text near the pointer: when the roof is closed | when it is open
  Clip       the file in this folder
  Function   "open" plays the animation to its end. The subsequent click plays it back. This function is in the plugin
             BlurTriggers, thus a line Script= is not necessary.

PLAY AN ANIMATION WITH A SCRIPT

  car.animate("roof.cycle", nil, 2.5, "roof motor.wav")

  "roof.cycle"       the animation
  nil                its end, or back to its start if it was played. Use 1 for its end and 0 for its start.
  2.5                the time in seconds
  "roof motor.wav"   the sound during the movement, from the folder "audio"

The plugins BlurTriggers 0.6 and BlurAddOns 0.17, or newer versions, are necessary.
)";

constexpr std::string_view kLua = R"(THE SCRIPTS OF THIS CAR

Put .lua files into this folder. The plugin BlurScriptHook runs them while you drive this car.
To set a script to off, put the character _ at the start of its name.

EXAMPLE: buttons.lua, for the trigger "Horn" in BlurTriggers.ini

  function horn(part, event, amount, trigger)
      car.sound("horn.wav", "Bonnet", 0.8)
  end

  part        the part that has the trigger
  event       what you did: "left", "right", "middle", "wheel" or "key"
  amount      how far you turned the mouse wheel
  trigger     the name of the trigger
  car.sound   plays a .wav file from the folder "audio". "Bonnet" is the position of the sound, and 0.8 is its volume.

FUNCTIONS THAT YOU CAN USE

  car.open("Door Left")        opens a part              car.animate("roof.cycle")    plays an animation
  car.close("Door Left")       closes a part             car.now()                    speed, gear, revolutions
  car.turn("Needle Speed", 90) turns a part              car.light("Reading")         sets a light in the cabin
  on_key("F6", function)       runs a function when you press a key
  on_frame(function)           runs a function for each frame
  use("chiron/roof.lua")       gives you the functions of a script in a different add-on
  electrics.values.kmh          reads a value of the car. Pages and other scripts use the same values.
  electrics.values.boost = 0.8  writes a value. A page of this car can show it.
  electrics.toggle("hazard")    sets the hazard lights to on or off

All functions, with examples: https://c6g3.github.io/BlurScriptHook/#helpers
Guide: https://github.com/C6G3/BlurScriptHook/blob/main/docs/MODDING.md

These scripts can see the race and change how the car drives. They cannot change menus, the profile, the network or files.

If a script does not run, press F8 in the game and type: scripts
)";

constexpr std::string_view kPages = R"(THE WEB PAGES OF THIS CAR

Put web pages (.html) into this folder, with all their files: .css, .js, pictures and fonts. The plugin BlurCef shows them on the
displays of the car. BlurCef.ini tells the plugin which display shows which page.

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
        {key + " flares.bin", "The glow around its lamps."},
        {"loc\\" + key + ".loc", "The name of the car, and the name of its manufacturer."},
        {"ui\\data\\" + key + ".bpr", "The picture for the menus, and the logo of the manufacturer."},
        {"models\\vehicles\\" + key + ".model", "The 3D model."},
        {"models\\vehicles\\wheels\\" + key + ".model", "The 3D model of the rims."},
        {"audio", "Sounds."},
        {"animations", "Animations, for example a roof that opens."},
        {"lua", "Scripts."},
        {"BlurCef", "Web pages for the displays of the car."},
        {"", ""},
        {"BlurAddOns.ini", "The name of this add-on, the local network, mirrors, lights in the cabin, indicators, underglow, horn and siren."},
        {"BlurAdvancedCamera.ini", "The position of the eyes of the driver."},
        {"BlurTriggers.ini", "The points on the car that you can click."},
        {"BlurCef.ini", "The displays that show a web page."}};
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
        {"interior", car.interior.empty() ? ";Interior=0 0.05 0.1" : "Interior=" + car.interior},
        {"triggers", car.triggers.empty() ? "" : "\n" + car.triggers},
        {"showroom", car.rev.empty() ? "" : " This file was made from " + car.rev + "."},
        {"engine", filled(engine, {{"key", car.key}})},
    };
    std::vector<std::pair<std::string, std::string>> texts;
    for (const auto& [path, text] : std::initializer_list<std::pair<const char*, std::string_view>>{{"README.txt", kReadme},
                                                                                                   {"BlurAddOns.ini", kAddOns},
                                                                                                   {"BlurAdvancedCamera.ini", kCamera},
                                                                                                   {"BlurTriggers.ini", kTriggers},
                                                                                                   {"BlurCef.ini", kCef},
                                                                                                   {"audio/README.txt", kAudio},
                                                                                                   {"animations/README.txt", kAnimations},
                                                                                                   {"lua/README.txt", kLua},
                                                                                                   {"BlurCef/README.txt", kPages}})
        texts.emplace_back(path, withLinesOfWindows(filled(text, values)));
    return texts;
}

} // namespace viewer::games::blur
