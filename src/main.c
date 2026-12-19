#include "YEEP144.h"
#include "YEEP144_BluetoothUART.h"
#include "YEEP144_DebugUART.h"
#include "YEEP144_I2C.h"
#include "YEEP144_GP2Y0E02B.h"
#include "YEEP144_HCSR04.h"
#include "YEEP144_TSOP4838.h"
#include "YEEP144_DCMotor.h"
#include "YEEP144_PushButton.h"
#include "stm32h563xx.h"
#include "stm32h5xx_hal.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

#define WHEEL_DIAMETER 4.75f // cm
#define WHEEL_CIRCUMFERENCE (M_PI * WHEEL_DIAMETER) // cm
#define COUNTS_PER_TURN 1788.0f
#define COUNTS_PER_CM (COUNTS_PER_TURN / WHEEL_CIRCUMFERENCE)
#define DISTANCE_BETWEEN_WHEELS 17.5f // cm

#define MOTOR_SPEED 1024 // percent of max speed
#define LEFT_MOTOR DCMOTOR1
#define RIGHT_MOTOR DCMOTOR2

#define GRID_X 29
#define GRID_Y 40

enum RobotState {
 STATE_STOP = 0,
 STATE_FORWARD,
 STATE_LEFT,
 STATE_RIGHT,
 STATE_READ_SENSORS
} currentState;


float usonic;
float ir[3];
float robot_x = 0.0f;
float robot_y = 0.0f;
float robot_theta = 0.0f;

bool usonicRead = false;
bool greenPressed = false;

uint16_t prev_counts[2];
uint16_t curr_counts[2];
int16_t delta_counts[2];
float turns[2] = {0.0f, 0.0f};
float cm_moved[2] = {0.0f, 0.0f};

int8_t occupancy_grid[GRID_X][GRID_Y];


void polarToCartesian(float distance, float theta, int *grid_x, int *grid_y){
    *grid_x = (int)(distance * cosf(theta));
    *grid_y = (int)(distance * sinf(theta));
}

void updateOccupancyGrid() {
    printf("Read value from sensors: front %.2f, left %.2f, right %.2f, ultrasonic %.2f\r\n", ir[0], ir[2], ir[1], usonic);
    float avgFrontDist = (ir[0] + usonic) / 2.0;
    int frontX, frontY;
    int leftX, leftY;
    int rightX, rightY; 
    polarToCartesian(avgFrontDist, robot_theta, &frontX, &frontY);
    polarToCartesian(ir[2], robot_theta + M_PI/2, &leftX, &leftY);
    polarToCartesian(ir[1], robot_theta - M_PI/2, &rightX, &rightY);
    frontX += (int)robot_x;
    frontY += (int)robot_y;
    leftX += (int)robot_x;
    leftY += (int)robot_y;
    rightX += (int)robot_x;
    rightY += (int)robot_y;
    // grid is 145cm x 200cm, with 5cm per grid cell, so 29x40 grid
    // e.g. if frontX = 10, frontY = 20, then occupancy_grid[2][4] = 1
    frontX = frontX / 5;
    frontY = frontY / 5;
    leftX = leftX / 5;
    leftY = leftY / 5;
    rightX = rightX / 5;
    rightY = rightY / 5;
    if (frontX >= 0 && frontX < GRID_X && frontY >= 0 && frontY < GRID_Y) {
        printf("Front sensor detected obstacle at grid (%d, %d)\r\n", frontX, frontY);
        occupancy_grid[frontX][frontY] = 1;
    } else {
        printf("Front sensor out of bounds: (%d, %d)\r\n", frontX, frontY);
    }
    if (leftX >= 0 && leftX < GRID_X && leftY >= 0 && leftY < GRID_Y) {
        printf("Left sensor detected obstacle at grid (%d, %d)\r\n", leftX, leftY);
        occupancy_grid[leftX][leftY] = 1;
    } else {
        printf("Left sensor out of bounds: (%d, %d)\r\n", leftX, leftY);
    }
    if (rightX >= 0 && rightX < GRID_X && rightY >= 0 && rightY < GRID_Y) {
        printf("Right sensor detected obstacle at grid (%d, %d)\r\n", rightX, rightY);
        occupancy_grid[rightX][rightY] = 1;
    } else {
        printf("Right sensor out of bounds: (%d, %d)\r\n", rightX, rightY);
    }
}

void update_odometry() {
    prev_counts[0] = curr_counts[0];
    prev_counts[1] = curr_counts[1];
    curr_counts[0] = YEEP144_Encoder1_Get();
    curr_counts[1] = YEEP144_Encoder2_Get();
    delta_counts[0] = (int16_t)(curr_counts[0] - prev_counts[0]);
    delta_counts[1] = (int16_t)(curr_counts[1] - prev_counts[1]);

    float delta_turns_left  = (float)delta_counts[0] / COUNTS_PER_TURN; // turns since last update
    float delta_turns_right = (float)delta_counts[1] / COUNTS_PER_TURN; // turns since last update
    float delta_DL = delta_turns_left  * WHEEL_CIRCUMFERENCE; // cm
    float delta_DR = delta_turns_right * WHEEL_CIRCUMFERENCE; // cm

    turns[0] += delta_turns_left;
    turns[1] -= delta_turns_right;
    cm_moved[0] += delta_DL;
    cm_moved[1] -= delta_DR;

    float delta_theta = (-delta_DR - delta_DL) / DISTANCE_BETWEEN_WHEELS; // radians
    float delta_D     = (-delta_DR + delta_DL) / 2.0f;

    robot_theta += delta_theta;
    robot_x += delta_D * cosf(delta_theta);
    robot_y += delta_D * sinf(delta_theta);

    printf("Turns: %.2f, %.2f\tCM: %.2f, %.2f\tX: %.2f, Y: %.2f, Theta: %.2f\r\n", turns[0], turns[1], cm_moved[0], cm_moved[1], robot_x, robot_y, robot_theta);
}

enum RobotState read_sensors() {
    // Stop all motors
    for (int i = 0; i < 3; i++) {
        YEEP144_I2C_MuxSelect(i);
        ir[i] = YEEP144_GP2Y0E02B_Read();
    }
    usonicRead = false;
    YEEP144_Ultrasonic1_Ping();
    while (!usonicRead) {
        HAL_Delay(500);
    }
    updateOccupancyGrid();
    // ir[0] is front, ir[1] is right, ir[2] is left
    // usonic is front
    float avgFrontDist = (ir[0] + usonic) / 2.0;
    printf("obsticle %.2fcm in front of me\r\n", avgFrontDist);
    if (avgFrontDist < 8.0) {
        printf("comparing left ir %.2f, and right ir %.2f\r\n", ir[2], ir[1]);
        // read left and right
        if (ir[2] < ir[1]) {
            // turn right
            return STATE_RIGHT;
        } else {
            // turn left
            return STATE_LEFT;
        }
    }
    return STATE_FORWARD;
}

enum RobotState behaviour_stop() {
    // Stop all motors
    printf("Stopping motors\r\n");
    YEEP144_DCMotor_SetSpeed(LEFT_MOTOR, DCMOTOR_MIN_SPEED);
    YEEP144_DCMotor_SetSpeed(RIGHT_MOTOR, DCMOTOR_MIN_SPEED);
    YEEP144_DCMotor_SetDirection(LEFT_MOTOR, DCMOTOR_STOP);
    YEEP144_DCMotor_SetDirection(RIGHT_MOTOR, DCMOTOR_STOP);
    // Start moving if a button is pressed
    if(greenPressed) {
        // Make sure to reset the button before returning
        greenPressed = false;
        return STATE_READ_SENSORS;
    }
    // Otherwise, stay stopped
    return STATE_STOP;
}

enum RobotState behaviour_forward() {
    // turn on motors
    printf("Starting forward motion\r\n");
    YEEP144_DCMotor_SetSpeed(LEFT_MOTOR, MOTOR_SPEED);
    YEEP144_DCMotor_SetSpeed(RIGHT_MOTOR, MOTOR_SPEED);
    YEEP144_DCMotor_SetDirection(LEFT_MOTOR, DCMOTOR_CCW);
    YEEP144_DCMotor_SetDirection(RIGHT_MOTOR, DCMOTOR_CW);
    // read sensors and decide what to do
    return read_sensors();
}

enum RobotState behaviour_left() {
    printf("Turning left\r\n");
    YEEP144_DCMotor_SetSpeed(LEFT_MOTOR, MOTOR_SPEED);
    YEEP144_DCMotor_SetSpeed(RIGHT_MOTOR, MOTOR_SPEED);
    YEEP144_DCMotor_SetDirection(LEFT_MOTOR, DCMOTOR_CW);
    YEEP144_DCMotor_SetDirection(RIGHT_MOTOR, DCMOTOR_CW);
    printf("start turning left\r\n");
    // turn 90 degrees left
    float currentTheta = robot_theta;
    while (robot_theta - currentTheta < M_PI/2) { // -90 degrees in radians
        update_odometry();
        printf("turned %.2f degrees, robottheta %.2f, currenttheta %.2f\r\n", robot_theta - currentTheta, robot_theta, currentTheta);

        continue;
    }
    printf("stop turning left\r\n");
    YEEP144_DCMotor_SetSpeed(LEFT_MOTOR, DCMOTOR_MIN_SPEED);
    YEEP144_DCMotor_SetSpeed(RIGHT_MOTOR, DCMOTOR_MIN_SPEED);
    YEEP144_DCMotor_SetDirection(LEFT_MOTOR, DCMOTOR_STOP);
    YEEP144_DCMotor_SetDirection(RIGHT_MOTOR, DCMOTOR_STOP);
    return read_sensors();
}

enum RobotState behaviour_right() {
    printf("Turning right\r\n");
    YEEP144_DCMotor_SetSpeed(LEFT_MOTOR, MOTOR_SPEED);
    YEEP144_DCMotor_SetSpeed(RIGHT_MOTOR, MOTOR_SPEED);
    YEEP144_DCMotor_SetDirection(LEFT_MOTOR, DCMOTOR_CCW);
    YEEP144_DCMotor_SetDirection(RIGHT_MOTOR, DCMOTOR_CCW);
    // turn 90 degrees left
    printf("start turning right\r\n");
    float currentTheta = robot_theta;
    while (robot_theta - currentTheta > -M_PI/2) { // 90 degrees in radians
        printf("turned %.2f degrees, robottheta %.2f, currenttheta %.2f\r\n", robot_theta - currentTheta, robot_theta, currentTheta);
        update_odometry();
        continue;
    }
    printf("stop turning right\r\n"); 
    YEEP144_DCMotor_SetSpeed(LEFT_MOTOR, DCMOTOR_MIN_SPEED);
    YEEP144_DCMotor_SetSpeed(RIGHT_MOTOR, DCMOTOR_MIN_SPEED);
    YEEP144_DCMotor_SetDirection(LEFT_MOTOR, DCMOTOR_STOP);
    YEEP144_DCMotor_SetDirection(RIGHT_MOTOR, DCMOTOR_STOP);
    return read_sensors();
}


int main(void){
    YEEP144_Init();
    YEEP144_DebugUART_Init();
    YEEP144_I2C_Init();
    YEEP144_Ultrasonic1_Init();
    YEEP144_TSOP4838_Init();
    YEEP144_DCMotor_Init();
    YEEP144_PushButton_GreenInit();
    YEEP144_BluetoothUART_Init();

    YEEP144_Encoder1_Init();
    YEEP144_Encoder2_Init();

    printf("Starting robot\r\n");

    curr_counts[0] = YEEP144_Encoder1_Get();
    curr_counts[1] = YEEP144_Encoder2_Get();

    for(int x = 0; x < GRID_X; x++){
        for(int y = 0; y < GRID_Y; y++){
            occupancy_grid[x][y] = -1;
        }
    }

    currentState = STATE_STOP;

    // uint8_t RxData[32] = {0};
    // uint16_t RxLen = 0;
    while (1) {
        printf("Current state: %d\r\n", currentState);
        switch (currentState) {
            case STATE_STOP:
                currentState = behaviour_stop();
                break;
            case STATE_FORWARD:
                currentState = behaviour_forward();
                break;
             case STATE_LEFT:
                // turn 90 degrees
                currentState = behaviour_left();
                break;
            case STATE_RIGHT:
                // turn 90 degrees
                currentState = behaviour_right();
                break;
            case STATE_READ_SENSORS:
                currentState = read_sensors();
                break;
            default:
                currentState = behaviour_stop();
        }

        update_odometry();
        
        // float time_run = (float)HAL_GetTick() / 1000.0;
        //  YEEP144_DebugUART_printf("%f,%f,%f\r\n", time_run, ir[0], ir[1], usonic);
       
        // uint8_t err = HAL_UARTEx_ReceiveToIdle(&huart3, RxData, 32, &RxLen, 1000);
       
        // if(YEEP144_TSOP4838_Received()){
        //     uint32_t code = YEEP144_TSOP4838_Read();
        //     YEEP144_DebugUART_printf("IR received: %02X\r\n", code);
        // }

        HAL_Delay(1000);
    }
}

void YEEP144_Ultrasonic1_Callback(uint16_t ticks) {
    usonic = YEEP144_Ultrasonic_TickTocm(ticks);
    usonicRead = true;
}

void YEEP144_PushButton_GreenCallback(void){
    printf("Green button pressed\r\n");
    greenPressed = true;
}

void YEEP144_PushButton_RedCallback(void){
    printf("Red button pressed\r\n");
    currentState = STATE_STOP;
}

