if (typeof CounterGeneration !== 'undefined')
	++CounterGeneration;
if (typeof CounterOnEvent === 'function')
	CounterOnEvent = function () {};

(function () {
var previous = contextPanel.SfTeamCounterRuntime;
if (previous && previous.dispose)
	previous.dispose();
var runtime = {active: true, timer: null, events: []};
contextPanel.SfTeamCounterRuntime = runtime;
runtime.dispose = function () {
	runtime.active = false;
	if (runtime.timer !== null) {
		$.CancelScheduled(runtime.timer);
		runtime.timer = null;
	}
	for (var event of runtime.events)
		$.UnregisterForUnhandledEvent(event.name, event.handle);
	runtime.events = [];
};
SfOffHooks.push(runtime.dispose);

var SetFailures = {};

var Set = function (panel, property, value) {
	if (!panel || !runtime.active || contextPanel.SfTeamCounterRuntime !== runtime)
		return;
	try {
		if (panel.style[property] !== value)
			panel.style[property] = value;
	} catch (error) {
		if (!SetFailures[property]) {
			SetFailures[property] = true;
			$.Msg('[f_sf] teamcounter ' + property + ' = ' + value + ': ' + error);
		}
	}
};

var SetAll = function (panel, styles) {
	for (var property in styles)
		Set(panel, property, styles[property]);
};

/* numbers = moi styles/hud/hudteamcounter.css ( botox-assets/moi ), class meaning = csgo client CCSGOHudTeamCounter */
var Plate = '#000000D4';

var Teams = {
	ct: {art: 'teamct', fill: '#72859dDD', border: '1px solid #454b51'},
	t: {art: 'teamt', fill: '#987344E0', border: '1px solid #483a2a'},
};

var Frames = {
	plain: {avatarMargin: '2px 1px 5px 1px', barTop: '-10px', barLeft: '-0.25px', barWidth: '48.7px'},
	white: {border: '3px solid #ffffff', avatarMargin: '0px -2px 0px -2px', barTop: '-11px', barLeft: '0.75px', barWidth: '46.7px'},
	spectate: {border: '3px solid #D8D8D8D8', avatarMargin: '0px -2px 0px -2px', barTop: '-11px', barLeft: '0.75px', barWidth: '46.7px'},
};

/* cs2 only parts moi has no place for */
var ChromeClasses = ['equipinfo__bg-container', 'equipinfo__container', 'healthbar__bg', 'healthbar__health-number',
	'equipinfo__row--health', 'AvatarL_BG', 'AvatarL__name', 'HTC__kills', 'prdr__root'];

var HideChrome = function (root) {
	for (var group of ChromeClasses) {
		var panels = root.FindChildrenWithClassTraverse(group);
		for (var at = 0; at < panels.length; ++at) {
			Set(panels[at], 'visibility', 'collapse');
			panels[at].RemoveClass(group);
		}
	}
	Set(root.FindChildTraverse('PlayerCount'), 'visibility', 'collapse');
};

var StyleScore = function (root) {
	SetAll(root.FindChildTraverse('ScoreAndTimeAndBomb'), {width: '79px', height: 'fit-children', verticalAlign: 'top',
		marginLeft: '1px', marginRight: '1px', marginBottom: '0px'});
	Set(root.FindChildTraverse('ScoreAndTime'), 'height', 'fit-children');
	Set(root.FindChildTraverse('GameTime'), 'height', '27px');
	SetAll(root.FindChildTraverse('Timer'), {backgroundColor: Plate, marginBottom: '1px'});

	var timer = root.FindChildTraverse('TimerText');
	if (timer) {
		var red = timer.BHasClass('teamcounter_red_timer');
		SetAll(timer, {fontFamily: 'Stratum2', fontWeight: 'bold', fontSize: '28px', letterSpacing: '0px', width: '100%',
			color: red ? '#ff0000' : '#ffffff', marginLeft: red ? '0px' : '2px', marginTop: '-3px', marginBottom: '4px'});
	}

	SetAll(root.FindChildTraverse('GameScore'), {marginTop: '1px', height: '27px'});
	for (var side of [['GameScore__BGL', 'marginRight', 'ScoreCT', '#6f9ec4'], ['GameScore__BGR', 'marginLeft', 'ScoreT', '#B99636']]) {
		for (var bg of root.FindChildrenWithClassTraverse(side[0])) {
			SetAll(bg, {backgroundColor: Plate, width: '39px', height: '24px'});
			Set(bg, side[1], '1px');
		}
		SetAll(root.FindChildTraverse(side[2]), {fontFamily: 'Stratum2', fontWeight: 'bold', fontSize: '22px', color: side[3],
			marginTop: '-1px', paddingTop: '1px'});
	}

	SetAll(root.FindChildTraverse('BombStatus'), {y: '-16px', height: '79px'});
	SetAll(root.FindChildTraverse('BombDefused'), {width: '80%', height: '80%', x: '7px'});
	for (var bomb of ['BombPlanted', 'BombPlantedLines', 'BombDefused']) {
		var icon = root.FindChildTraverse(bomb);
		if (icon && !icon.BHasClass('additive'))
			icon.AddClass('additive');
	}
};

var CountSide = function (box, root) {
	for (var at = box; at && at !== root; at = at.GetParent()) {
		if (at.BHasClass('team__large_container--left'))
			return 'alive-ct';
		if (at.BHasClass('team__large_container--right'))
			return 'alive-t';
	}
	return null;
};

/* player count instead of avatars: moi AliveBackgroundCT / T */
var StyleCompact = function (root, compact) {
	for (var row of [['TeamLargeCT', 'marginRight', '-2px'], ['TeamLargeT', 'marginLeft', '6px']]) {
		var tiles = root.FindChildTraverse(row[0]);
		Set(tiles, 'visibility', compact ? 'collapse' : 'visible');
		Set(tiles, row[1], row[2]);
	}

	for (var fresh of root.FindChildrenWithClassTraverse('TeamLarge__PlayerCount')) {
		var side = CountSide(fresh, root);
		if (!side)
			continue;
		fresh.AddClass(side);
		fresh.RemoveClass('TeamLarge__PlayerCount');
	}

	for (var team of [['alive-ct', 'alivect', 'right'], ['alive-t', 'alivet', 'left']])
		for (var box of root.FindChildrenWithClassTraverse(team[0])) {
			PaintArt(box, team[1]);
			SetAll(box, {visibility: compact ? 'visible' : 'collapse', opacity: '1.0', width: '50px', height: '53px',
				horizontalAlign: team[2], verticalAlign: 'top', marginLeft: '3px', marginRight: '3px', paddingTop: '2px',
				fontFamily: 'Stratum2', fontWeight: 'bold', fontSize: '40px', color: '#ffffff',
				textShadow: '0px 0px 2px 4.0 #000000', textAlign: 'center'});
			for (var alive of box.Children())
				SetAll(alive, {fontFamily: 'Stratum2', fontWeight: 'light', fontSize: '13px', color: '#999999', opacity: '0.57',
					textShadow: '1px 1px 1px 2.0 #000000', textAlign: 'center', horizontalAlign: 'center', verticalAlign: 'top',
					marginTop: '36px', marginLeft: '0px', marginRight: '0px', width: '100%', height: '14px', y: '0px'});
		}
};

var StyleTile = function (tile, team) {
	var imageBg = tile.FindChildTraverse('AvatarL__ImageBG');
	var bar = tile.FindChildTraverse('HealthBar');
	var skull = tile.FindChildTraverse('Skull');
	if (!imageBg || !bar || !skull)
		return;

	var dead = tile.BHasClass('dead');
	var kind = tile.BHasClass('Avatar__SpectateTarget') ? 'spectate'
		: imageBg.BHasClass('Avatar__PlayerOutline--White') ? 'white' : 'plain';
	var low = bar.BHasClass('Avatar__HealthBar--Red');
	var friend = skull.BHasClass('Avatar__Skull--Red');
	var stamp = [team, dead, kind, low, friend, ArtNonce].join('|');
	if (tile.TcStamp === stamp)
		return;
	tile.TcStamp = stamp;

	var look = Teams[team];
	var frame = Frames[kind];

	SetAll(tile.FindChildTraverse('Visible'), {width: '62px', height: '62px', marginLeft: '-2.25px', marginRight: '-2.25px',
		horizontalAlign: 'left', overflow: 'noclip'});
	/* dead: frame + avatar gone, only the skull stays */
	SetAll(imageBg, {visibility: dead ? 'collapse' : 'visible', width: '85%', height: '58px', backgroundColor: look.fill,
		border: frame.border || look.border, opacity: '1.0'});

	/* the avatar picture covers this art; a bot has none, so its team emblem shows */
	var avatar = tile.FindChildTraverse('AvatarImage');
	PaintArt(avatar, look.art);
	SetAll(avatar, {width: '100%', height: '100%', margin: frame.avatarMargin, horizontalAlign: 'center', verticalAlign: 'top',
		brightness: '1.0'});

	SetAll(tile.FindChildTraverse('HealthBarContainer'), {width: frame.barWidth, height: '4px', horizontalAlign: 'left',
		marginTop: frame.barTop, marginLeft: frame.barLeft, marginRight: '0px', marginBottom: '0px'});
	bar.RemoveClass('AvatarL__HealthBar'); /* stock additive blend + brightness 10 */
	SetAll(bar, {height: '100%', opacity: '0.9', backgroundColor: low ? '#EA5151' : '#8fa387'});

	skull.SetImage(ArtUrl('aliveskull'));
	SetAll(skull, {visibility: 'visible', width: '42px', height: '42px', x: '4.5px', y: '9px', padding: '0px',
		horizontalAlign: 'left', verticalAlign: 'top', washColor: friend ? '#252525' : '#2F2F2F', opacity: friend ? '0.32' : '0.6'});

	var dot = tile.FindChildTraverse('PlayerColor');
	PaintArt(dot, 'playercolor', {size: '24px 11px', position: '50% 0%'});
	SetAll(dot, {border: '0px solid #00000000', width: '24px', height: '15px', y: '-2px', marginRight: '9.5px',
		horizontalAlign: 'center', verticalAlign: 'top', opacity: '0.9', brightness: '1.4', zIndex: '1'});

	SetAll(tile.FindChildTraverse('Bot'), {width: '40px', height: '40px', x: '-5px', y: '6px', opacity: '0.8'});
	SetAll(tile.FindChildTraverse('Dominated'), {x: '3px', y: '5px', horizontalAlign: 'left', verticalAlign: 'top'});
	SetAll(tile.FindChildTraverse('Nemesis'), {x: '10px', y: '8px', horizontalAlign: 'left', verticalAlign: 'top'});
	SetAll(tile.FindChildTraverse('Sound'), {horizontalAlign: 'left', verticalAlign: 'bottom'});
	for (var id of ['PlayerLetter', 'PlayerNumber', 'C4', 'DefuseKit'])
		Set(tile.FindChildTraverse(id), 'visibility', 'collapse');
};

var CounterApply = function () {
	var root = contextPanel.FindChildTraverse('HudTeamCounter');
	if (!root)
		return;
	StyleScore(root);
	StyleCompact(root, root.BHasClass('PlayerCountInsteadOfAvatars'));
	for (var row of [['TeamLargeCT', 'ct'], ['TeamLargeT', 't']]) {
		var tiles = root.FindChildTraverse(row[0]);
		if (tiles)
			for (var tile of tiles.FindChildrenWithClassTraverse('AvatarLargeSnippet'))
				StyleTile(tile, row[1]);
	}
	HideChrome(root);
};

var CounterTick = function () {
	if (!runtime.active || contextPanel.SfTeamCounterRuntime !== runtime)
		return;
	try {
		CounterApply();
	} catch (error) {
		if (!SetFailures.tick) {
			SetFailures.tick = true;
			$.Msg('[f_sf] teamcounter: ' + error);
		}
	}
	runtime.timer = $.Schedule(0.25, CounterTick);
};

var CounterOnEvent = function () {
	if (!runtime.active || contextPanel.SfTeamCounterRuntime !== runtime)
		return;
	if (runtime.timer !== null)
		$.CancelScheduled(runtime.timer);
	CounterTick();
};
for (var eventName of ['OnRoundStart', 'OnRoundFreezeTimeEnd', 'Player_Death']) {
	runtime.events.push({
		name: eventName,
		handle: $.RegisterForUnhandledEvent(eventName, CounterOnEvent)
	});
}
CounterTick();
})();
