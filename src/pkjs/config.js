/*
 * Clay settings page. Selects are sent as strings; the watch validates them
 * against its own bounds and ignores anything it does not recognise.
 */
module.exports = [
  {
    type: 'heading',
    defaultValue: 'termface'
  },
  {
    type: 'text',
    defaultValue:
      'The clock and date sizes reflow the whole face: the rows below them ' +
      'move and resize to fit whatever the clock and date take.'
  },
  {
    type: 'section',
    items: [
      { type: 'heading', defaultValue: 'Type sizes' },
      {
        type: 'select',
        messageKey: 'CFG_TIME_SIZE',
        label: 'Clock',
        defaultValue: '62',
        options: [
          { label: '48 px', value: '48' },
          { label: '56 px', value: '56' },
          { label: '60 px', value: '60' },
          { label: '62 px - default', value: '62' },
          { label: '64 px', value: '64' }
        ]
      },
      {
        type: 'select',
        messageKey: 'CFG_DATE_SIZE',
        label: 'Date',
        defaultValue: '26',
        options: [
          { label: '18 px', value: '18' },
          { label: '20 px', value: '20' },
          { label: '22 px', value: '22' },
          { label: '24 px', value: '24' },
          { label: '26 px - default', value: '26' },
          { label: '28 px', value: '28' }
        ]
      }
    ]
  },
  {
    type: 'section',
    items: [
      { type: 'heading', defaultValue: 'Stat pages' },
      {
        type: 'select',
        messageKey: 'CFG_PAGE_REVERT',
        label: 'Back to page 1 after',
        description: 'A tap or wrist flick shows the next page; the face returns to page 1 by itself.',
        defaultValue: '15',
        options: [
          { label: '5 seconds', value: '5' },
          { label: '10 seconds', value: '10' },
          { label: '15 seconds - default', value: '15' },
          { label: '30 seconds', value: '30' },
          { label: '1 minute', value: '60' }
        ]
      }
    ]
  },
  {
    type: 'section',
    items: [
      { type: 'heading', defaultValue: 'Weather' },
      {
        type: 'toggle',
        messageKey: 'CFG_FAHRENHEIT',
        label: 'Fahrenheit',
        description: 'Applies to Open-Meteo. With the Pebble app\'s weather plugin on, the unit follows the app\'s own setting.',
        defaultValue: false
      },
      {
        type: 'select',
        messageKey: 'CFG_WX_INTERVAL',
        label: 'Refresh every',
        defaultValue: '30',
        options: [
          { label: '15 minutes', value: '15' },
          { label: '30 minutes - default', value: '30' },
          { label: '1 hour', value: '60' },
          { label: '2 hours', value: '120' }
        ]
      },
      {
        type: 'select',
        messageKey: 'CFG_WX_STALE',
        label: 'Dim when older than',
        description: 'Temperature and sky turn grey once no update has arrived for this long, e.g. with the phone out of reach.',
        defaultValue: '3',
        options: [
          { label: '1 hour', value: '1' },
          { label: '2 hours', value: '2' },
          { label: '3 hours - default', value: '3' },
          { label: '6 hours', value: '6' },
          { label: '12 hours', value: '12' }
        ]
      }
    ]
  },
  {
    type: 'section',
    items: [
      { type: 'heading', defaultValue: 'Location' },
      {
        type: 'toggle',
        messageKey: 'CFG_HIGH_ACCURACY',
        label: 'Precise location (GPS)',
        description: 'For sunrise, sunset and Open-Meteo. Off, the phone answers from network positioning alone. Turn it on if those rows stay empty, e.g. on a phone without network positioning; the phone may then wake its GPS on each refresh.',
        defaultValue: false
      },
      {
        type: 'select',
        messageKey: 'CFG_POS_MAX_AGE',
        label: 'Use the last known location for',
        description: 'When the phone cannot get a position, sunrise, sunset and Open-Meteo use the last one it had, kept on the phone to about 1 km. Rows filled that way are drawn grey.',
        defaultValue: '7',
        options: [
          { label: 'Never', value: '-1' },
          { label: '1 day', value: '1' },
          { label: '7 days - default', value: '7' },
          { label: '30 days', value: '30' },
          { label: 'No limit', value: '0' }
        ]
      }
    ]
  },
  {
    type: 'section',
    items: [
      { type: 'heading', defaultValue: 'Battery' },
      {
        type: 'select',
        messageKey: 'CFG_BATT_WARN',
        label: 'Yellow at or below',
        defaultValue: '30',
        options: [
          { label: '20 %', value: '20' },
          { label: '30 % - default', value: '30' },
          { label: '40 %', value: '40' },
          { label: '50 %', value: '50' }
        ]
      },
      {
        type: 'select',
        messageKey: 'CFG_BATT_ALERT',
        label: 'Red at or below',
        defaultValue: '15',
        options: [
          { label: '5 %', value: '5' },
          { label: '10 %', value: '10' },
          { label: '15 % - default', value: '15' },
          { label: '20 %', value: '20' }
        ]
      }
    ]
  },
  {
    type: 'submit',
    defaultValue: 'Save'
  }
];
