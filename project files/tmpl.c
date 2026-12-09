/** !
 * Battleship implementation
 *
 * @file battleship.c
 *
 * @author Jacob Smith
 */

// headers
#include "tmpl.h"
#include "main.h"
#include "seg7.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
extern ADC_HandleTypeDef hadc1;

// forward declarations
static void poll_switches ( void );
static void poll_potentiometers ( void );
static void store_message ( const char *p_message );

static void state_start(void);
static void state_p1_place(void);
static void state_p2_place(void);
static void state_p1_turn(void);
static void state_p2_turn(void);
static void state_result(void);
static void display_refresh(void);
static unsigned char ascii_to_segment(char character);
static bool segment_is_on(unsigned char segment, bool should_blink, bool should_dim);
static void draw_cursor(map _map);
static bool place_ship(player *p);
static bool button_pressed(void);
static bool fire_shot(player *attacker, player *defender);
static bool player_has_won(player *attacker);
static void reset_game(void);
static bool start_button_pressed(void);
static volatile uint8_t miss_mask[8] = {0};


// data
// Seven-segment display buffer.
// Each byte represents the eight segments of one digit.
// A set bit means that the segment should be illuminated.
static volatile uint8_t display_buffer[8] = {0};

// Current digit being refreshed.
static uint8_t display_digit = 0;
static uint8_t brightness_counter = 0;

static uint8_t next_display_buffer[8] = {0};
static uint8_t next_miss_mask[8] = {0};

#define MESSAGE_BUFFER_SIZE 32

static char message_buffer[MESSAGE_BUFFER_SIZE] = {0};
static size_t message_length = 0;
/* Start fully on-screen (not -8) so the title is visible immediately
 * instead of leaving the display blank for the first few seconds. */
static int message_offset = 0;
static unsigned int message_last_update = 0;

static bool shot_fired = false;
static int winning_player = -1;

static fn_state *_pfn_states[] =
{
	[STATE_START]    = state_start,
	[STATE_P1_PLACE] = state_p1_place,
	[STATE_P2_PLACE] = state_p2_place,
	[STATE_P1_TURN]  = state_p1_turn,
	[STATE_P2_TURN]  = state_p2_turn,
	[STATE_RESULT]   = state_result,
};

struct
{
	unsigned short sw;     // the switches (16 switches -> 16 bits -> short)
	unsigned short ld;     // the led's (16 leds -> 16 bits -> short)
	bool pc10;             // true IF PC10 is down ELSE false
	bool pc11;             // true IF PC11 is down ELSE false
	unsigned short _pa[3]; // raw potentiometer values (3 potentiometers -> 3 values -> array of 3 shorts)
	unsigned char cursor_x;
	unsigned char cursor_y;
	bool cursor_vertical;
	volatile unsigned int time;     // the time (in ms) since the board started (incremented by timer interrupt)
	unsigned int placement_error_time;
	bool button_pressed;
}
device_state =
{
	.sw   = 0,
	.ld   = 0,
	.pc10 = false,
	.pc11 = false,
	._pa  =
	{
		0, // <- PA1
		0, // <- PA2
		0, // <- PA3
	},
    .cursor_x = 0,
    .cursor_y = 0,
    .cursor_vertical = false,
    .time = 0,
	.button_pressed = false,
	.placement_error_time = 0,
};

// Player data
player players[PLAYER_QUANTITY] = {0};

/**
 * Refreshes one digit of the seven-segment display.
 * Called once per millisecond by TIM7.
 */
static void display_refresh(void)
{
    // Get the current digit's segment pattern.
    uint8_t pattern = display_buffer[display_digit];

    // Apply 50% brightness to MISS segments.
    if (brightness_counter == 0)
    {
        pattern &= ~miss_mask[display_digit];
    }

    // Present the segment data and select this digit (active-low), keeping
    // every other digit select high.
    GPIOE->ODR = (0xFF00 | ((~pattern) & 0x00FF)) & ~(1U << (display_digit + 8));

    // Latch the character into the selected digit by driving all digit
    // selects high. This matches the seg7 library's proven sequence; without
    // it the latch captures "all segments off" and the display stays blank.
    GPIOE->ODR |= 0xFF00;

    // Advance to the next digit.
    display_digit++;

    if (display_digit >= 8)
        display_digit = 0;

    // Advance brightness counter once per complete display scan.
    if (display_digit == 0)
        brightness_counter = !brightness_counter;
}



/**
 * HAL timer callback.
 */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM7)
    {
        timer_step();
        display_refresh();
    }
}

void input_poll ( void ) {

	// poll the switches
	poll_switches();

	// poll the potentiometers
	poll_potentiometers();

	// todo: poll any other input devices
	//

	// done
	return;
}

static void poll_switches(void)
{
    uint16_t pins = (uint16_t)GPIOC->IDR;

    // PC10 and PC11 are active-low pushbuttons.
    device_state.pc10 = !(pins & GPIO_PIN_10);
    device_state.pc11 = !(pins & GPIO_PIN_11);

    // Remove the button pins and the pins that are not switches.
    // PC0 is OTG_FS_PowerSwitchOn (driven high by firmware), and
    // PC3/PC7/PC10/PC12 belong to the audio (SPI2/I2S3) alternate functions.
    device_state.sw = (uint16_t)(pins & ~(GPIO_PIN_0 | GPIO_PIN_3 | GPIO_PIN_7
                                          | GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12));

    // PC0 cannot select the orientation: it is driven high by the USB power
    // switch, so it always reads 1 and would force the vertical map forever.
    // Use an architecture switch instead, on PC2 (input, active-high).
    device_state.cursor_vertical = (device_state.sw & GPIO_PIN_2) != 0;
}

/**
 * Detects a new press of PC11.
 * Returns true only once per press.
 */

static bool button_pressed(void)
{
    static bool previous_state = false;
    static unsigned int last_press_time = 0;

    bool pressed = device_state.pc11 && !previous_state;

    previous_state = device_state.pc11;

    if (pressed)
    {
        if ((device_state.time - last_press_time) >= 50U)
        {
            last_press_time = device_state.time;
            return true;
        }
    }

    return false;
}


/**
 * Detects a new press of PC10.
 */

static bool start_button_pressed(void)
{
    static bool previous_state = false;
    static unsigned int last_press_time = 0;

    bool pressed = device_state.pc10 && !previous_state;

    previous_state = device_state.pc10;

    if (pressed)
    {
        if ((device_state.time - last_press_time) >= 50U)
        {
            last_press_time = device_state.time;
            return true;
        }
    }

    return false;
}


static void poll_potentiometers(void)
{
    if (HAL_ADC_Start(&hadc1) != HAL_OK)
        return;

    for (int i = 0; i < 3; i++)
    {
        if (HAL_ADC_PollForConversion(&hadc1, 10) != HAL_OK)
        {
            HAL_ADC_Stop(&hadc1);
            return;
        }

        device_state._pa[i] =
            (unsigned short)HAL_ADC_GetValue(&hadc1);
    }

    HAL_ADC_Stop(&hadc1);

    // Convert potentiometer readings into cursor coordinates.
    if (device_state.cursor_vertical)
    {
        // Vertical map: 16 columns, 2 rows.
        device_state.cursor_x = (device_state._pa[0] * 16U) / 4096U;
        device_state.cursor_y = (device_state._pa[1] * 2U) / 4096U;

        // Clamp coordinates to valid array indices.
        if (device_state.cursor_x > 15)
            device_state.cursor_x = 15;

        if (device_state.cursor_y > 1)
            device_state.cursor_y = 1;
    }
    else
    {
        // Horizontal map: 8 columns, 3 rows.
        device_state.cursor_x = (device_state._pa[0] * 8U) / 4096U;
        device_state.cursor_y = (device_state._pa[1] * 3U) / 4096U;

        // Clamp coordinates to valid array indices.
        if (device_state.cursor_x > 7)
            device_state.cursor_x = 7;

        if (device_state.cursor_y > 2)
            device_state.cursor_y = 2;
    }
}


extern void timer_step ( void ) {

	// todo: call this function from the SysTick handler
	//

	// increment the time
	device_state.time++;

	// done
	return;
}

/**
 * Converts a map into the seven-segment display buffer.
 *
 * Each digit represents one column of the board.
 */
void draw_board(map _map)
{
    for (int i = 0; i < 8; i++)
    {
        unsigned char pattern = 0;
        uint8_t dim_pattern = 0;

        // Horizontal positions
        if (segment_is_on(_map.horizontal[0][i], ((device_state.time / ((device_state.time < device_state.placement_error_time) ? 75U : 250U)) % 2U) == 0U, false))
            pattern |= SEG7_TOP;

        if (segment_is_on(_map.horizontal[1][i], ((device_state.time / ((device_state.time < device_state.placement_error_time) ? 75U : 250U)) % 2U) == 0U, false))
            pattern |= SEG7_MIDDLE;

        if (segment_is_on(_map.horizontal[2][i], ((device_state.time / ((device_state.time < device_state.placement_error_time) ? 75U : 250U)) % 2U) == 0U, false))
            pattern |= SEG7_BOTTOM;

        // Vertical positions
        if (segment_is_on(_map.vertical[0][i * 2], ((device_state.time / ((device_state.time < device_state.placement_error_time) ? 75U : 250U)) % 2U) == 0U, false))
            pattern |= SEG7_TOP_LEFT;

        if (segment_is_on(_map.vertical[0][i * 2 + 1], ((device_state.time / ((device_state.time < device_state.placement_error_time) ? 75U : 250U)) % 2U) == 0U, false))
            pattern |= SEG7_TOP_RIGHT;

        if (segment_is_on(_map.vertical[1][i * 2], ((device_state.time / ((device_state.time < device_state.placement_error_time) ? 75U : 250U)) % 2U) == 0U, false))
            pattern |= SEG7_BOTTOM_LEFT;

        if (segment_is_on(_map.vertical[1][i * 2 + 1], ((device_state.time / ((device_state.time < device_state.placement_error_time) ? 75U : 250U)) % 2U) == 0U, false))
            pattern |= SEG7_BOTTOM_RIGHT;

        if (_map.horizontal[0][i] == MISS)
            dim_pattern |= SEG7_TOP;

        if (_map.horizontal[1][i] == MISS)
            dim_pattern |= SEG7_MIDDLE;

        if (_map.horizontal[2][i] == MISS)
            dim_pattern |= SEG7_BOTTOM;

        if (_map.vertical[0][i * 2] == MISS)
            dim_pattern |= SEG7_TOP_LEFT;

        if (_map.vertical[0][i * 2 + 1] == MISS)
            dim_pattern |= SEG7_TOP_RIGHT;

        if (_map.vertical[1][i * 2] == MISS)
            dim_pattern |= SEG7_BOTTOM_LEFT;

        if (_map.vertical[1][i * 2 + 1] == MISS)
            dim_pattern |= SEG7_BOTTOM_RIGHT;

        // Save the MISS mask for this digit.
        next_miss_mask[i] = dim_pattern;
        next_display_buffer[i] = pattern;
    }
    __disable_irq();

    for (int i = 0; i < 8; i++)
    {
        display_buffer[i] = next_display_buffer[i];
        miss_mask[i] = next_miss_mask[i];
    }

    __enable_irq();
}


static void draw_cursor(map _map)
{

    if (device_state.cursor_vertical)
    {
    	if (_map.vertical[device_state.cursor_y][device_state.cursor_x] == STILL ||
    	    device_state.time < device_state.placement_error_time)
    	{
    	    _map.vertical[device_state.cursor_y][device_state.cursor_x] = CURSOR;
    	}
    }
    else
    {
    	if (_map.horizontal[device_state.cursor_y][device_state.cursor_x] == STILL ||
    	    device_state.time < device_state.placement_error_time)
    	{
    	    _map.horizontal[device_state.cursor_y][device_state.cursor_x] = CURSOR;
    	}
    }

    draw_board(_map);
}



void game_logic(void)
{
    static int state = STATE_START;

    // Run the function for the current state.
    _pfn_states[state]();

    // Handle state transitions.
    switch (state)
    {
        case STATE_START:
        	if (start_button_pressed())
        	    state = STATE_P1_PLACE;
            break;

        case STATE_P1_PLACE:
            if (players[PLAYER_A].boats >= 5)
            {
                state = STATE_P2_PLACE;
            }
            break;

        case STATE_P2_PLACE:
            if (players[PLAYER_B].boats >= 5)
            {
                state = STATE_P1_TURN;
            }
            break;

        case STATE_P1_TURN:
            if (winning_player != -1)
            {
                state = STATE_RESULT;
            }
            else if (shot_fired)
            {
                shot_fired = false;
                state = STATE_P2_TURN;
            }
            break;

        case STATE_P2_TURN:
            if (winning_player != -1)
            {
                state = STATE_RESULT;
            }
            else if (shot_fired)
            {
                shot_fired = false;
                state = STATE_P1_TURN;
            }
            break;
        case STATE_RESULT:
        	if (start_button_pressed())
            {
                reset_game();
                state = STATE_START;
            }
            break;

        default:
            state = STATE_START;
    }

    return;
}

static void state_start(void)
{
    store_message("BATTLESHIP");

    // Move the message one position every 250 milliseconds.
    if ((device_state.time - message_last_update) >= 250U)
    {
        message_last_update = device_state.time;

        if (message_offset >= (int)message_length)
            message_offset = -8;
        else
            message_offset++;
    }

    // Update all eight display digits.
    for (int i = 0; i < 8; i++)
    {
        int character_index = message_offset + i;

        if (character_index >= 0 &&
            character_index < (int)message_length)
        {
            next_display_buffer[i] =
                ascii_to_segment(message_buffer[character_index]);
        }
        else
        {
            next_display_buffer[i] = 0;
        }

        // The title screen has no MISS segments.
        next_miss_mask[i] = 0;
    }
    __disable_irq();

    for (int i = 0; i < 8; i++)
    {
        display_buffer[i] = next_display_buffer[i];
        miss_mask[i] = next_miss_mask[i];
    }

    __enable_irq();
}

static void state_p1_place(void)
{
	store_message("PLAYER 1");

	draw_cursor(players[PLAYER_A].maps[SHIP]);

    if (button_pressed())
    {
        bool placed = place_ship(&players[PLAYER_A]);

        if (!placed)
            device_state.placement_error_time = device_state.time + 500;
    }
}

static void state_p2_place(void)
{
	store_message("PLAYER 2");
	draw_cursor(players[PLAYER_B].maps[SHIP]);

    if (button_pressed())
    {
        bool placed = place_ship(&players[PLAYER_B]);

        if (!placed)
            device_state.placement_error_time = device_state.time + 500;
    }
}



static void state_p1_turn(void)
{
	store_message("PLAYER 1");
	draw_cursor(players[PLAYER_A].maps[SHOT]);

    if (button_pressed())
    {
        if (fire_shot(&players[PLAYER_A], &players[PLAYER_B]))
        {
            shot_fired = true;

            if (player_has_won(&players[PLAYER_A]))
            {
                shot_fired = false;
                winning_player = PLAYER_A;
            }
        }
    }

    return;
}





static void state_p2_turn(void)
{
	store_message("PLAYER 2");
	draw_cursor(players[PLAYER_B].maps[SHOT]);

    if (button_pressed())
    {
        if (fire_shot(&players[PLAYER_B], &players[PLAYER_A]))
        {
            shot_fired = true;

            if (player_has_won(&players[PLAYER_B]))
            {
                shot_fired = false;
                winning_player = PLAYER_B;
            }
        }
    }

    return;
}




static void state_result(void)
{
    if (winning_player == PLAYER_A)
    {
        draw_board(players[PLAYER_A].maps[SHOT]);
    }
    else if (winning_player == PLAYER_B)
    {
        draw_board(players[PLAYER_B].maps[SHOT]);
    }

    return;
}


/**
 * Determines whether a map segment should be illuminated.
 *
 * STILL  = off
 * HIT    = full brightness
 * MISS   = dimmed brightness
 * CURSOR = blinking
 */
static bool segment_is_on(unsigned char segment, bool should_blink, bool should_dim)
{
    switch (segment)
    {
        case STILL:
            return false;

        case HIT:
            return true;

        case MISS:
            return !should_dim;

        case CURSOR:
            return should_blink;

        default:
            return false;
    }
}

/**
 * Attempts to place the next ship at the cursor position.
 *
 * First three ships occupy one segment.
 * Last two ships occupy two adjacent segments.
 */
static bool place_ship(player *p)
{
    unsigned char length = (p->boats < 3) ? 1 : 2;

    if (p->boats >= 5)
        return false;

    if (device_state.cursor_vertical)
    {
        unsigned char row = device_state.cursor_y;
        unsigned char col = device_state.cursor_x;

        // Check that the ship fits.
        if (col + length > 16)
            return false;

        // Check that all required positions are empty.
        for (int i = 0; i < length; i++)
        {
            if (p->maps[SHIP].vertical[row][col + i] != STILL)
                return false;
        }

        // Place the ship.
        for (int i = 0; i < length; i++)
            p->maps[SHIP].vertical[row][col + i] = HIT;
    }
    else
    {
        unsigned char row = device_state.cursor_y;
        unsigned char col = device_state.cursor_x;

        // Check that the ship fits.
        if (col + length > 8)
            return false;

        // Check that all required positions are empty.
        for (int i = 0; i < length; i++)
        {
            if (p->maps[SHIP].horizontal[row][col + i] != STILL)
                return false;
        }

        // Place the ship.
        for (int i = 0; i < length; i++)
            p->maps[SHIP].horizontal[row][col + i] = HIT;
    }

    p->boats++;

    return true;
}


/**
 * Attempts to fire at the selected position on the defender's board.
 *
 * Returns true if the shot was valid, false if already fired upon.
 */
static bool fire_shot(player *attacker, player *defender)
{
    unsigned char result;

    if (device_state.cursor_vertical)
    {
        unsigned char row = device_state.cursor_y;
        unsigned char col = device_state.cursor_x;

        if (attacker->maps[SHOT].vertical[row][col] != STILL)
            return false;

        result = (defender->maps[SHIP].vertical[row][col] == HIT)
            ? HIT : MISS;

        attacker->maps[SHOT].vertical[row][col] = result;
    }
    else
    {
        unsigned char row = device_state.cursor_y;
        unsigned char col = device_state.cursor_x;

        if (attacker->maps[SHOT].horizontal[row][col] != STILL)
            return false;

        result = (defender->maps[SHIP].horizontal[row][col] == HIT)
            ? HIT : MISS;

        attacker->maps[SHOT].horizontal[row][col] = result;
    }

    return true;
}


/**
 * Checks whether the attacker has hit all seven enemy ship segments.
 */
static bool player_has_won(player *attacker)
{
    unsigned char hits = 0;
    if(attacker.equals(&players[PLAYER_A])){
    	store_message("PLAYER 1 WON!!");
    }
    else{
    	store_message("PLAYER 2 WON!!");
    }


    for (int row = 0; row < 3; row++)
    {
        for (int col = 0; col < 8; col++)
        {
            if (attacker->maps[SHOT].horizontal[row][col] == HIT)
                hits++;
        }
    }

    for (int row = 0; row < 2; row++)
    {
        for (int col = 0; col < 16; col++)
        {
            if (attacker->maps[SHOT].vertical[row][col] == HIT)
                hits++;
        }
    }

    return hits >= 7;
}


/**
 * Resets all game data for a new game.
 */
static void reset_game(void)
{
    for (int p = 0; p < PLAYER_QUANTITY; p++)
    {
        players[p].boats = 0;

        for (int row = 0; row < 3; row++)
        {
            for (int col = 0; col < 8; col++)
            {
                players[p].maps[SHIP].horizontal[row][col] = STILL;
                players[p].maps[SHOT].horizontal[row][col] = STILL;
            }
        }

        for (int row = 0; row < 2; row++)
        {
            for (int col = 0; col < 16; col++)
            {
                players[p].maps[SHIP].vertical[row][col] = STILL;
                players[p].maps[SHOT].vertical[row][col] = STILL;
            }
        }
    }

    winning_player = -1;
    shot_fired = false;

    // Reset cursor position and orientation.
    device_state.cursor_x = 0;
    device_state.cursor_y = 0;
    device_state.cursor_vertical = false;

    // Reset placement error feedback.
    device_state.placement_error_time = 0;

    for (int i = 0; i < 8; i++)
    {
        next_display_buffer[i] = 0;
        next_miss_mask[i] = 0;
    }

}


/**
 * Converts an ASCII character into a seven-segment pattern.
 * A set bit represents an illuminated segment.
 */
static unsigned char ascii_to_segment(char character)
{
    switch (character)
    {
        case '0': return 0x3F;
        case '1': return 0x06;
        case '2': return 0x5B;
        case '3': return 0x4F;
        case '4': return 0x66;
        case '5': return 0x6D;
        case '6': return 0x7D;
        case '7': return 0x07;
        case '8': return 0x7F;
        case '9': return 0x6F;

        case 'A': return 0x77;
        case 'B': return 0x7C;
        case 'C': return 0x39;
        case 'D': return 0x5E;
        case 'E': return 0x79;
        case 'F': return 0x71;
        case 'G': return 0x3D;
        case 'H': return 0x76;
        case 'I': return 0x06;
        case 'J': return 0x1E;
        case 'L': return 0x38;
        case 'N': return 0x54;
        case 'O': return 0x3F;
        case 'P': return 0x73;
        case 'R': return 0x50;
        case 'S': return 0x6D;
        case 'T': return 0x78;
        case 'U': return 0x3E;
        case 'Y': return 0x6E;

        case ' ': return 0x00;
        case '-': return 0x40;

        default: return 0x00;
    }
}

/**
 * Stores a message for the seven-segment display.
 */
static void store_message(const char *p_message)
{
    size_t length = 0;

    while (length < MESSAGE_BUFFER_SIZE - 1 &&
           p_message[length] != '\0')
    {
        length++;
    }

    bool changed = (length != message_length);

    for (size_t i = 0; i < length && !changed; i++)
    {
        if (message_buffer[i] != p_message[i])
            changed = true;
    }

    if (!changed)
        return;

    for (size_t i = 0; i < length; i++)
        message_buffer[i] = p_message[i];

    message_buffer[length] = '\0';

    message_length = length;
    /* Restart fully on-screen so the new message is visible immediately. */
    message_offset = 0;
    message_last_update = device_state.time;
}

