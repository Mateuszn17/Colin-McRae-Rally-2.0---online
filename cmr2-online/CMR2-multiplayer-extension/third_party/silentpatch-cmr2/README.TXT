SilentPatch for Colin McRae Rally 2.0
Build 1
Last update - 08.08.2015


DESCRIPTION

	Here we have the first non-GTA related game in the SilentPatch series, this time I have gone back to one
	of the very first games I played and made it compatible with modern systems.

	Fixes featured in this plugin:

	* The game now handles ALL aspect ratios properly. That means the game will not be horribly scretched when playing
	  in widescreen anymore.
	* The game now defaults to borderless windowed mode. This change gets rid of a DirectDraw bug on Windows 8 and newer,
	  which would make the game run in a window even if fullscreen is requested, also affecting performance negatively.
	  Fullscreen borderless windowed mode does not have any of these issues, and looks identical to real fullscreen.
	  Both windowed and borderless can be toggled via SPCMR2.ini file.
	* When playing in windowed mode (borderless or not), the game can handle Alt+Tab properly now.
	* All dependencies on registry keys have been removed. This makes the game fully portable and also fixes an
	  occasional issue, where the game would not launch without Administrator privileges (due to an incorrect way
	  the game was reading registry keys).
	* Logging has been removed for good (since it would never log anything anyway). The game used to create
	  a log file in C:\ which would often make the game require Administrator privileges to run.
	* Regions can now be switched via the INI file. Depending on the game version, it has different region directories
	  included in CountrySpecific directory. Now, if you have more than one region installed, you can easily switch
	  between them.
	* Field of View can now be adjusted via the INI file. You can select any value in 30.0 - 150.0 range.
	* Support for non-Full installation methods has been removed. On the plus side, the game will never ask for a CD now.


INSTALLATION

	Easy as pie. You only need to extract archive contents to your Colin McRae Rally 2.0 directory, overwriting
	old files. You can use the INI file to configure some patch properties, make sure you check it before
	you try out the patch!


CONTACT

	zdanio95@gmail.com - e-mail
	zdanio95 - Skype

If you like my work and wish to help me out, feel free to support me via PayPal to the
above e-mail address - any support is greatly appreciated! :)

Subscribe to my YouTube channel for more footage from my mods!
https://www.youtube.com/user/CookiePLMonster

Follow my Twitter account to be up to all my mods updates!
http://twitter.com/__silent_