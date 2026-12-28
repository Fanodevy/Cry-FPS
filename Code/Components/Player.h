// Copyright 2017-2020 Crytek GmbH / Crytek Group. All rights reserved.
#pragma once

#include <CryPhysics/physinterface.h>
#include <DefaultComponents/Cameras/CameraComponent.h>
#include <DefaultComponents/Input/InputComponent.h>
#include <DefaultComponents/Physics/CharacterControllerComponent.h>
#include <DefaultComponents/Geometry/AdvancedAnimationComponent.h>


class CPlayerComponent final : public IEntityComponent
{
	
public:
	CPlayerComponent() = default;
	virtual ~CPlayerComponent() = default;

	virtual void Initialize() override;

	virtual Cry::Entity::EventFlags GetEventMask() const override;
	virtual void ProcessEvent(const SEntityEvent& event) override;

	static void ReflectType(Schematyc::CTypeDesc<CPlayerComponent>& desc)
	{
		desc.SetGUID("{63F4C0C6-32AF-4ACB-8FB0-57D45DD14725}"_cry_guid);
		desc.AddMember(&CPlayerComponent::m_rotationSpeed, 'prs', "playerrotationspeed", "Player Rotation Speed", "Sets the speed of the players rotation", ZERO);
		desc.AddMember(&CPlayerComponent::m_cameraDefaultPos, 'cdp', "cameradefaultpos", "Camera Default Position", "Sets camera default position",ZERO);
		desc.AddMember(&CPlayerComponent::m_rotationLimitsMinPitch, 'cpm', "camerapitchmin", "Camera Pitch Min", "Sets Minimum rotation value for camera pitch", ZERO);
		desc.AddMember(&CPlayerComponent::m_rotationLimitsMaxPitch, 'cpx', "camerapitchmax", "Camera Pitch Max", "Sets Maximum rotation value for camera pitch", ZERO);

		// Momentum
		desc.AddMember(&CPlayerComponent::m_maxRunSpeed, 'mrs', "maxrunspeed", "Max Run Speed", "Speed reached by running (m/s). Momentum can exceed it.", 7.f);
		desc.AddMember(&CPlayerComponent::m_groundAcceleration, 'gac', "groundacceleration", "Ground Acceleration", "How fast the player reaches the run speed and turns (m/s2)", 60.f);
		desc.AddMember(&CPlayerComponent::m_groundFriction, 'gfr', "groundfriction", "Ground Friction", "Braking on the ground without input (m/s2)", 45.f);
		desc.AddMember(&CPlayerComponent::m_overspeedFriction, 'ofr', "overspeedfriction", "Overspeed Friction", "Braking on the ground above the run speed while moving (m/s2)", 6.f);
		desc.AddMember(&CPlayerComponent::m_airAcceleration, 'aac', "airacceleration", "Air Acceleration", "Steering strength in the air (m/s2)", 25.f);

		// Jump
		desc.AddMember(&CPlayerComponent::m_jumpHeight, 'jht', "jumpheightmeters", "Jump Height", "Height of the ground jump (m)", 1.4f);
		desc.AddMember(&CPlayerComponent::m_airJumpHeight, 'ajh', "airjumpheightmeters", "Air Jump Height", "Height of the double jump (m)", 1.2f);
		desc.AddMember(&CPlayerComponent::m_maxAirJumps, 'maj', "maxairjumps", "Max Air Jumps", "Jumps available in the air, restored on landing", 1);
		desc.AddMember(&CPlayerComponent::m_riseGravity, 'rgr', "risegravity", "Rise Gravity", "Gravity while going up (m/s2)", 18.f);
		desc.AddMember(&CPlayerComponent::m_fallGravity, 'fgr', "fallgravity", "Fall Gravity", "Gravity while going down (m/s2)", 28.f);
		desc.AddMember(&CPlayerComponent::m_coyoteTime, 'cyt', "coyotetime", "Coyote Time", "Time after leaving a ledge during which a ground jump is still allowed (s)", 0.1f);
		desc.AddMember(&CPlayerComponent::m_jumpBufferTime, 'jbt', "jumpbuffertime", "Jump Buffer Time", "Time during which a jump pressed too early is remembered (s)", 0.12f);

		// Slide
		desc.AddMember(&CPlayerComponent::m_slideMinSpeed, 'sms', "slideminspeed", "Slide Min Speed", "Speed required to start a slide (m/s)", 4.f);
		desc.AddMember(&CPlayerComponent::m_slideEndSpeed, 'ses', "slideendspeed", "Slide End Speed", "The slide stops below this speed (m/s)", 3.f);
		desc.AddMember(&CPlayerComponent::m_slideBoost, 'sbo', "slideboost", "Slide Boost", "Speed added when a slide starts (m/s)", 3.f);
		desc.AddMember(&CPlayerComponent::m_slideBoostMaxSpeed, 'sbm', "slideboostmaxspeed", "Slide Boost Max Speed", "The slide boost never raises the speed above this value (m/s)", 11.f);
		desc.AddMember(&CPlayerComponent::m_slideBoostCooldown, 'sbc', "slideboostcooldown", "Slide Boost Cooldown", "Time between two slide boosts (s)", 1.f);
		desc.AddMember(&CPlayerComponent::m_slideFriction, 'sfr', "slidefriction", "Slide Friction", "Braking while sliding (m/s2)", 4.f);
		desc.AddMember(&CPlayerComponent::m_slideSlopeAcceleration, 'ssa', "slideslopeacceleration", "Slide Slope Acceleration", "Pull of the slopes while sliding (m/s2)", 18.f);
		desc.AddMember(&CPlayerComponent::m_slideMaxSlopeSpeed, 'smx', "slidemaxslopespeed", "Slide Max Slope Speed", "Slopes never raise the speed above this value (m/s)", 18.f);
		desc.AddMember(&CPlayerComponent::m_slideSteering, 'sst', "slidesteering", "Slide Steering", "Steering strength while sliding (m/s2)", 10.f);
		desc.AddMember(&CPlayerComponent::m_slideHeightRatio, 'shr', "slideheightratio", "Slide Height Ratio", "Height of the collider while sliding, relative to standing", 0.55f);
		desc.AddMember(&CPlayerComponent::m_slideCameraDrop, 'scd', "slidecameradrop", "Slide Camera Drop", "How much the camera goes down while sliding (m)", 0.8f);
		desc.AddMember(&CPlayerComponent::m_crouchSpeed, 'crs', "crouchspeed", "Crouch Speed", "Speed when a ceiling prevents standing up (m/s)", 3.f);

		// Dash
		desc.AddMember(&CPlayerComponent::m_dashSpeed, 'dsp', "dashspeed", "Dash Speed", "Speed during the dash (m/s)", 22.f);
		desc.AddMember(&CPlayerComponent::m_dashDuration, 'ddu', "dashduration", "Dash Duration", "Duration of the dash (s)", 0.15f);
		desc.AddMember(&CPlayerComponent::m_dashExitSpeed, 'dex', "dashexitspeed", "Dash Exit Speed", "Minimum speed kept after the dash (m/s). A higher speed before the dash is kept.", 12.f);
		desc.AddMember(&CPlayerComponent::m_dashCooldown, 'dco', "dashcooldown", "Dash Cooldown", "Time between the end of a dash and the next one (s)", 0.6f);
		desc.AddMember(&CPlayerComponent::m_maxAirDashes, 'mad', "maxairdashes", "Max Air Dashes", "Dashes available in the air, restored on landing", 1);
	}

private:
	enum class EMovementState
	{
		Grounded,
		Airborne,
		Sliding,
		Dashing
	};

	Cry::DefaultComponents::CCameraComponent* m_pCameraComponent = nullptr;
	Cry::DefaultComponents::CInputComponent* m_pInputComponent = nullptr;
	Cry::DefaultComponents::CCharacterControllerComponent* m_pCharacterController = nullptr;
	Cry::DefaultComponents::CAdvancedAnimationComponent* m_pAdvancedAnimationComponent = nullptr;

	// Input: one value per key, so that releasing a key never cancels the opposite one
	float m_inputForward = 0.f;
	float m_inputBack = 0.f;
	float m_inputRight = 0.f;
	float m_inputLeft = 0.f;

	// Momentum settings
	float m_maxRunSpeed = 7.f;
	float m_groundAcceleration = 60.f;
	float m_groundFriction = 45.f;
	float m_overspeedFriction = 6.f;
	float m_airAcceleration = 25.f;

	// Jump settings
	float m_jumpHeight = 1.4f;
	float m_airJumpHeight = 1.2f;
	int m_maxAirJumps = 1;
	float m_riseGravity = 18.f;
	float m_fallGravity = 28.f;
	float m_coyoteTime = 0.1f;
	float m_jumpBufferTime = 0.12f;

	// Slide settings
	float m_slideMinSpeed = 4.f;
	float m_slideEndSpeed = 3.f;
	float m_slideBoost = 3.f;
	float m_slideBoostMaxSpeed = 11.f;
	float m_slideBoostCooldown = 1.f;
	float m_slideFriction = 4.f;
	float m_slideSlopeAcceleration = 18.f;
	float m_slideMaxSlopeSpeed = 18.f;
	float m_slideSteering = 10.f;
	float m_slideHeightRatio = 0.55f;
	float m_slideCameraDrop = 0.8f;
	float m_crouchSpeed = 3.f;

	// Dash settings
	float m_dashSpeed = 22.f;
	float m_dashDuration = 0.15f;
	float m_dashExitSpeed = 12.f;
	float m_dashCooldown = 0.6f;
	int m_maxAirDashes = 1;

	// Movement state
	EMovementState m_state = EMovementState::Airborne;
	Vec2 m_velocity = ZERO; // Persistent horizontal velocity, world space. The physics engine owns the vertical one.
	float m_blockedTime = 0.f;
	float m_coyoteTimer = 0.f;
	float m_jumpBufferTimer = 0.f;
	float m_takeoffTimer = 0.f;
	int m_airJumpsLeft = 0;
	float m_appliedGravity = 0.f;

	// Slide state
	bool m_wantsSlide = false; // Set by the key press, cleared by its release or when a slide runs out of speed
	float m_slideBoostTimer = 0.f;
	bool m_isLow = false; // The collider is lowered. Can outlast the slide under a low ceiling.
	pe_player_dimensions m_standingDimensions;
	float m_cameraDrop = 0.f;

	// Dash state
	Vec2 m_dashDirection = ZERO;
	float m_dashEntrySpeed = 0.f;
	float m_dashTimer = 0.f;
	float m_dashCooldownTimer = 0.f;
	float m_dashBufferTimer = 0.f;
	int m_airDashesLeft = 0;

	float m_rotationSpeed = 0.002f;
	Vec2 m_mouseDeltaRotation = ZERO;
	Quat m_lookOrientation = IDENTITY;
	Vec3 m_cameraDefaultPos = {0.f,0.f,1.75f};

	float m_rotationLimitsMinPitch = -0.85f;
	float m_rotationLimitsMaxPitch = 1.5f;

	void InitInputs();

	void Movement(float frameTime);
	void Camera(float frameTime);

	Vec2 GetWishDirection() const;
	void ClipVelocityToObstacles(const Vec3& actualVelocity, const Vec3& groundNormal, float frameTime);
	void UpdateGroundVelocity(const Vec2& wishDirection, float frameTime);
	void UpdateAirVelocity(const Vec2& wishDirection, float frameTime);
	void UpdateSlideVelocity(const Vec2& wishDirection, const Vec3& groundNormal, float frameTime);
	void UpdateSlideState(bool isGrounded);
	bool TryDash(const Vec2& wishDirection, bool isGrounded);
	void EndDash();
	void UpdateStance();
	bool ResizeCollider(float reduction);
	bool CanStandUp() const;
	bool TryJump(bool isGrounded);
	void Jump(float height);
	void Launch(float verticalSpeed);
	void ApplyGravity(float gravity);

	void Reset();
};
