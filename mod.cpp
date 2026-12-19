{
	"geode": "6.0.0",
	"gd": {
		"win": "2.2091",
		"android": "2.2091",
		"mac": "2.2091",
		"ios": "2.2091"
	},
	"id": "zacino.auto-decorator",
	"name": "Zacino's Auto Decorator",
	"version": "v1.0.0",
	"developer": "Zacino",
	"description": "Decorates your level automatically, live while you build, in the style you pick.",
	"settings": {
		"style": {
			"type": "string",
			"name": "Decoration Style",
			"description": "Which style of decoration to use.",
			"default": "Clean",
			"one-of": ["Clean", "Spooky", "Cosmic", "Neon"]
		},
		"realtime": {
			"type": "bool",
			"name": "Real-time Decorating",
			"description": "Decorate automatically whenever you place a block.",
			"default": true
		},
		"density": {
			"type": "int",
			"name": "Density (%)",
			"description": "Chance that a block gets decorated.",
			"default": 60,
			"min": 5,
			"max": 100,
			"control": { "slider": true }
		}
	}
}
