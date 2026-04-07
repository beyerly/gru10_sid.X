
#include "mcc_generated_files/system/system.h"
#include "mcc_generated_files/peripheral/dac1.h"
#include "mcc_generated_files/timer/tmr0.h"

#define VIA_CA1 PORTAbits.RA5  // output handshake back to VIA
#define VIA_CA2 PORTAbits.RA4  // input data ready
#define CPU_DATA PORTC  // 
#define DACOUT PORTAbits.RA0  // 
#define VREF PORTAbits.RA1  // 


// RA0 is DAC output
// RA1 is analog vref input

// Fixed sample rate for the DAC output (our interrupt frequency)
// SampleRate = Fosc / (4 * Prescaler * (256 - PR2 + 1))
// 31250 Hz = 16,000,000 / (4 * 1 * (128 + 1))
#define SAMPLE_RATE 31250

// Define the number of voices (oscillators)
#define NUM_VOICES 1
#define ACCUMULATOR_BITS 16 // Using a 16-bit phase accumulator
#define LOOKUP_BITS 8       // Log2(NUM_SAMPLES), e.g., 2^6 = 64


// SID addresses
#define OSC0_FREQ 0
#define OSC1_FREQ 1
#define OSC0_VOL 2
#define OSC1_VOL 3

// Commands
#define CMD_RECEIVE_ADDRESS 0        // VIA->SID
#define CMD_RECEIVE_SINGLE_DATA 1    // VIA->SID
#define CMD_SEND_SINGLE_DATA 2       // SID->VIA



// Structure to hold the state of a single sine wave voice
typedef struct {
    uint16_t phase_accumulator;
    uint16_t phase_increment;
    uint8_t volume;
} Wave;

// Create an array of Wave objects for polyphony
volatile Wave waves[NUM_VOICES];

const uint8_t sine_wave_table[256] = {
    128,131,134,137,140,143,146,149,152,156,159,162,165,168,171,174,176,179,182,185,188,191,193,196,199,201,204,206,209,211,213,216,218,220,222,224,226,228,230,232,234,236,237,239,240,242,243,245,246,247,248,249,250,251,252,252,253,254,254,255,255,255,255,255,255,255,255,255,255,255,254,254,253,252,252,251,250,249,248,247,246,245,243,242,240,239,237,236,234,232,230,228,226,224,222,220,218,216,213,211,209,206,204,201,199,196,193,191,188,185,182,179,176,174,171,168,165,162,159,156,152,149,146,143,140,137,134,131,128,124,121,118,115,112,109,106,103,99,96,93,90,87,84,81,79,76,73,70,67,64,62,59,56,54,51,49,46,44,42,39,37,35,33,31,29,27,25,23,21,19,18,16,15,13,12,10,9,8,7,6,5,4,3,3,2,1,1,0,0,0,0,0,0,0,0,0,0,0,1,1,2,3,3,4,5,6,7,8,9,10,12,13,15,16,18,19,21,23,25,27,29,31,33,35,37,39,42,44,46,49,51,54,56,59,62,64,67,70,73,76,79,81,84,87,90,93,96,99,103,106,109,112,115,118,121,124
//    128,130,132,134,136,138,140,142,144,146,148,150,152,154,156,158,160,162,164,166,168,170,172,174,176,178,180,182,184,186,188,190,192,194,196,198,200,202,204,206,208,210,212,214,216,218,220,222,224,226,228,230,232,234,236,238,240,242,244,246,248,250,252,254,255,254,252,250,248,246,244,242,240,238,236,234,232,230,228,226,224,222,220,218,216,214,212,210,208,206,204,202,200,198,196,194,192,190,188,186,184,182,180,178,176,174,172,170,168,166,164,162,160,158,156,154,152,150,148,146,144,142,140,138,136,134,132,130,128,126,124,122,120,118,116,114,112,110,108,106,104,102,100,98,96,94,92,90,88,86,84,82,80,78,76,74,72,70,68,66,64,62,60,58,56,54,52,50,48,46,44,42,40,38,36,34,32,30,28,26,24,22,20,18,16,14,12,10,8,6,4,2,0,2,4,6,8,10,12,14,16,18,20,22,24,26,28,30,32,34,36,38,40,42,44,46,48,50,52,54,56,58,60,62,64,66,68,70,72,74,76,78,80,82,84,86,88,90,92,94,96,98,100,102,104,106,108,110,112,114,116,118,120,122,124,126
};

const uint16_t freq_lookup[8] = {
    200,300,400,500,600,700,800,1200
};

enum SID_State {
    Cmd,
    ReceiveAddress,    // Assigned 0 by default
    ReceiveSingleData,
    SendSingleData,
    WaitForDataTaken
};

enum SID_State state = Cmd;
  

/**
 * @brief Calculates the phase increment for a target frequency and assigns it to a voice.
 * @param voice_index The voice to modify (0 to NUM_VOICES-1).
 * @param freq_hz The desired frequency in Hertz.
 */
void set_frequency(uint8_t voice_index, uint16_t freq_hz) {
    if (voice_index >= NUM_VOICES) return;

    // Calculate the phase increment using 32-bit intermediate for precision
    // Formula: phase_increment = (frequency * 65536) / sample_rate
    uint32_t increment = (uint32_t)freq_hz * (1UL << ACCUMULATOR_BITS);
    increment /= SAMPLE_RATE;

    waves[voice_index].phase_increment = (uint16_t)increment;
    waves[voice_index].phase_accumulator = 0;
}

void set_volume(uint8_t voice_index, uint8_t vol) {
    if (voice_index >= NUM_VOICES) return;
    waves[voice_index].volume = vol;
}
unsigned char get_volume(uint8_t voice_index) {
    if (voice_index >= NUM_VOICES) return 0;
    return waves[voice_index].volume;
}


//const unsigned char square_wave_table[256] = {
//    128,130,132,134,136,138,140,142,144,146,148,150,152,154,156,158,160,162,164,166,168,170,172,174,176,178,180,182,184,186,188,190,192,194,196,198,200,202,204,206,208,210,212,214,216,218,220,222,224,226,228,230,232,234,236,238,240,242,244,246,248,250,252,254,255,254,252,250,248,246,244,242,240,238,236,234,232,230,228,226,224,222,220,218,216,214,212,210,208,206,204,202,200,198,196,194,192,190,188,186,184,182,180,178,176,174,172,170,168,166,164,162,160,158,156,154,152,150,148,146,144,142,140,138,136,134,132,130,128,126,124,122,120,118,116,114,112,110,108,106,104,102,100,98,96,94,92,90,88,86,84,82,80,78,76,74,72,70,68,66,64,62,60,58,56,54,52,50,48,46,44,42,40,38,36,34,32,30,28,26,24,22,20,18,16,14,12,10,8,6,4,2,0,2,4,6,8,10,12,14,16,18,20,22,24,26,28,30,32,34,36,38,40,42,44,46,48,50,52,54,56,58,60,62,64,66,68,70,72,74,76,78,80,82,84,86,88,90,92,94,96,98,100,102,104,106,108,110,112,114,116,118,120,122,124,126
//};


unsigned int value;
uint8_t data;
uint8_t address;

void __interrupt() ISR(void) {
    // Check if the interrupt was triggered by Timer2
    if (INTCONbits.TMR0IF) {
        TMR0_Reload();
        // Clear the Timer2 interrupt flag to allow the next interrupt
        INTCONbits.TMR0IF = 0;
        uint16_t total_sample = 0; // Use a wider type to prevent overflow during summation
        uint8_t table_index;

        
        // --- Summation Loop ---
 //       for (uint8_t i = 0; i < NUM_VOICES; i++) {

        // unrolled , seems there's a performance issue otherwise?
        table_index = (uint8_t) (waves[0].phase_accumulator >> (ACCUMULATOR_BITS - LOOKUP_BITS)) & 0xFF;
        total_sample += (uint16_t) sine_wave_table[table_index]  >> 2;
        waves[0].phase_accumulator += waves[0].phase_increment;

//        table_index = (uint8_t) (waves[1].phase_accumulator >> (ACCUMULATOR_BITS - LOOKUP_BITS)) & 0xFF;
//        total_sample += (uint16_t) sine_wave_table[table_index]  >> 2;
//        waves[1].phase_accumulator += waves[1].phase_increment;

        // --- Averaging and Output ---
        // Divide the total by the number of voices to get the average sample
        // This scales the output to prevent clipping and fit within the DAC's 8-bit range
       //uint8_t final_output = (uint8_t) total_sample / NUM_VOICES;
        uint8_t final_output = (uint8_t) total_sample;
        // Write the combined, scaled sample to the DAC
        DAC1CON1 = final_output;
    }
    else if (INTCONbits.IOCIF){
        // RA4 negative edge of CPU VIA CA2, data ready on PORTC
        if (state == Cmd) {
            data = CPU_DATA;
            switch (data) {
                case CMD_RECEIVE_ADDRESS:
                    state = ReceiveAddress;
                    // Notify VIA data taken
                    VIA_CA1 = 1; 
                    VIA_CA1 = 0;
                    break;
                case CMD_RECEIVE_SINGLE_DATA:
                    state = ReceiveSingleData;
                    // Notify VIA data taken
                    VIA_CA1 = 1; 
                    VIA_CA1 = 0;
                    break;
                case CMD_SEND_SINGLE_DATA:
                    // Notify VIA data taken
                    VIA_CA1 = 1; 
                    VIA_CA1 = 0;
                    // CPU will set PA as input
                    // Set PORTC as output 
                    TRISC = 0x00;
//                    switch (address) {
//                        case OSC0_VOL:
//                            data = 3; //get_volume(OSC0_VOL);
//                            break;
//                        case OSC1_VOL:
//                            data = 4;
//                            break;
//                        default:
//                            data = 5;
//                            break;
//                    }
//                    //CPU_DATA = data;
                    CPU_DATA = address;
                    // Notify VIA data ready
                    VIA_CA1 = 1; 
                    VIA_CA1 = 0;
                    state = WaitForDataTaken;
                    // Wait until VIA data taken
                    //while(VIA_CA2 == 1);
                    // PORTC back to input
                    //TRISC = 0xFF;
                    //state = Cmd;
                    break;
                default:
                    break;
            }
        }
        else if (state == ReceiveAddress) {
            address = CPU_DATA;
            state = Cmd;
            // Notify VIA data taken
            VIA_CA1 = 1; 
            VIA_CA1 = 0;
        }
        else if (state == ReceiveSingleData) {
            data = CPU_DATA;
            switch (address) {
                case OSC0_VOL:
                    set_volume(0, data);
                    break;
                case OSC1_VOL:
                    set_volume(1, data);
                    break;
               // case OSC0_FREQ:
                //    set_frequency(0, data); // Voice 0: C4 note
               //     break;
                default:
                    // OCS frequency address, OCS0_FREQ
                    set_frequency(address, freq_lookup[data]);
                    break;
            }
            state = Cmd;
            // Notify VIA data taken
            VIA_CA1 = 1; 
            VIA_CA1 = 0;
        }
        else if (state == WaitForDataTaken) {
            TRISC = 0xFF;
            state = Cmd;
        }
        IOCAFbits.IOCAF4 = 0;
        INTCONbits.IOCIF = 0;
    }
}

void _INTERRUPT_Initialize(void) {
    INTCONbits.TMR0IE = 1;
    INTCONbits.PEIE = 1; // Enable peripheral interrupts
    INTCONbits.GIE = 1;  // Enable global interrupts
}

int main(void)
{
//    SYSTEM_Initialize();
    CLOCK_Initialize();
    PIN_MANAGER_Initialize();
    DAC1_Initialize();
    TMR0_Initialize();
    _INTERRUPT_Initialize();
    
                
    TRISAbits.TRISA0 = 1;
    TRISAbits.TRISA1 = 1;
    ANSELAbits.ANSA1 = 1;  // RA1 is analog vref input

    
//    TRISAbits.TRISA1 = 1;
//    ANSELAbits.ANSA1 = 1;
            
//    DAC1CON1 = 0xF;
    address = 0;
    data = 0;
    VIA_CA1 = 0;   // handshake init
    set_frequency(0, 0); // Voice 0: C4 note
   // set_frequency(1, 1200); // Voice 0: C4 note
    set_volume(0, 128);
 //   set_volume(1, 128);
    while (1) {
    }    
}