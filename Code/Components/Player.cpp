// Copyright 2017-2020 Crytek GmbH / Crytek Group. All rights reserved.
#include "StdAfx.h"
#include "Player.h"

#include <CrySchematyc/Env/Elements/EnvComponent.h>
#include <CryCore/StaticInstanceList.h>
#include <CrySchematyc/Env/IEnvRegistrar.h>

#include <algorithm>

namespace
{
	static void RegisterPlayerComponent(Schematyc::IEnvRegistrar& registrar)
	{
		Schematyc::CEnvRegistrationScope scope = registrar.Scope(IEntity::GetEntityScopeGUID());
		{
			Schematyc::CEnvRegistrationScope componentScope = scope.Register(SCHEMATYC_MAKE_ENV_COMPONENT(CPlayerComponent));
		}
	}

	CRY_STATIC_AUTO_REGISTER_FUNCTION(&RegisterPlayerComponent);

	// Longest step simulated in one frame, so that a hitch does not launch the player
	constexpr float kMaxFrameTime = 0.05f;

	// The physics needs a few steps to leave the ground: ignore ground contact meanwhile
	constexpr float kTakeoffTime = 0.1f;

	// The measured velocity is averaged by the physics and lags behind ours.
	// Only a large gap that lasts means that an obstacle is blocking the player.
	constexpr float kBlockedSpeedGap = 3.f;
	constexpr float kBlockedTime = 0.12f;

	Vec2 MoveTowards(const Vec2& current, const Vec2& target, float maxStep)
	{
		const Vec2 delta = target - current;
		const float distance = delta.GetLength();
		return distance <= maxStep ? target : current + delta * (maxStep / distance);
	}
}

void CPlayerComponent::Initialize()
{
	m_pCameraComponent = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CCameraComponent>();
	m_pInputComponent = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CInputComponent>();
	m_pCharacterController = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CCharacterControllerComponent>();
	m_pAdvancedAnimationComponent = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CAdvancedAnimationComponent>();
}

Cry::Entity::EventFlags CPlayerComponent::GetEventMask() const
{
	return Cry::Entity::EEvent::GameplayStarted | Cry::Entity::EEvent::Update | Cry::Entity::EEvent::Reset;
}

void CPlayerComponent::ProcessEvent(const SEntityEvent& event)
{
	switch (event.event) {
		case Cry::Entity::EEvent::GameplayStarted: {
			InitInputs();
		}
		break;

		case Cry::Entity::EEvent::Update:
		{
			Movement(event.fParam[0]);
			Camera();
		}
		break;

		case Cry::Entity::EEvent::Reset: {
			Reset();
		}
		break;
	}
}

void CPlayerComponent::InitInputs()
{
	m_pInputComponent->RegisterAction("player", "moveforward", [this](int activationMode, float value) {m_inputForward = value; });
	m_pInputComponent->BindAction("player", "moveforward", eAID_KeyboardMouse, eKI_W);

	m_pInputComponent->RegisterAction("player", "moveback", [this](int activationMode, float value) {m_inputBack = value; });
	m_pInputComponent->BindAction("player", "moveback", eAID_KeyboardMouse, eKI_S);

	m_pInputComponent->RegisterAction("player", "moveright", [this](int activationMode, float value) {m_inputRight = value; });
	m_pInputComponent->BindAction("player", "moveright", eAID_KeyboardMouse, eKI_D);

	m_pInputComponent->RegisterAction("player", "moveleft", [this](int activationMode, float value) {m_inputLeft = value; });
	m_pInputComponent->BindAction("player", "moveleft", eAID_KeyboardMouse, eKI_A);

	m_pInputComponent->RegisterAction("player", "yaw", [this](int activationMode, float value) {m_mouseDeltaRotation.y = -value; });
	m_pInputComponent->BindAction("player", "yaw", eAID_KeyboardMouse, eKI_MouseY);

	m_pInputComponent->RegisterAction("player", "pitch", [this](int activationMode, float value) {m_mouseDeltaRotation.x = -value; });
	m_pInputComponent->BindAction("player", "pitch", eAID_KeyboardMouse, eKI_MouseX);

	m_pInputComponent->RegisterAction("player", "jump", [this](int activationMode, float value) {  if (activationMode == eAAM_OnPress) m_jumpBufferTimer = m_jumpBufferTime; });
	m_pInputComponent->BindAction("player", "jump", eAID_KeyboardMouse, eKI_Space);
}

void CPlayerComponent::Movement(float frameTime)
{
	IPhysicalEntity* pPhysics = m_pEntity->GetPhysics();
	if (!pPhysics)
		return;

	frameTime = std::min(frameTime, kMaxFrameTime);
	m_coyoteTimer = std::max(m_coyoteTimer - frameTime, 0.f);
	m_takeoffTimer = std::max(m_takeoffTimer - frameTime, 0.f);

	pe_status_living status;
	const Vec3 actualVelocity = pPhysics->GetStatus(&status) ? status.vel : Vec3(0.f, 0.f, 0.f);

	const bool isGrounded = m_takeoffTimer <= 0.f && m_pCharacterController->IsOnGround();
	if (isGrounded)
	{
		m_coyoteTimer = m_coyoteTime;
		m_airJumpsLeft = m_maxAirJumps;
	}

	ClipVelocityToObstacles(actualVelocity, frameTime);

	// Jump before the ground friction, so that a buffered jump keeps all the landing speed
	const bool hasJumped = TryJump(isGrounded);
	m_jumpBufferTimer = std::max(m_jumpBufferTimer - frameTime, 0.f);
	if (hasJumped)
		return;

	const Vec2 wishDirection = GetWishDirection();
	if (isGrounded)
		UpdateGroundVelocity(wishDirection, frameTime);
	else
		UpdateAirVelocity(wishDirection, frameTime);

	const bool isFalling = !isGrounded && m_takeoffTimer <= 0.f && actualVelocity.z < 0.f;
	ApplyGravity(isFalling ? m_fallGravity : m_riseGravity);

	m_pCharacterController->SetVelocity(Vec3(m_velocity.x, m_velocity.y, 0.f));
}

Vec2 CPlayerComponent::GetWishDirection() const
{
	const Vec3 localDirection(m_inputRight - m_inputLeft, m_inputForward - m_inputBack, 0.f);
	const Vec3 worldDirection = m_pEntity->GetWorldRotation() * localDirection;

	const Vec2 direction(worldDirection.x, worldDirection.y);
	const float length = direction.GetLength();
	return length > 0.01f ? direction * (1.f / length) : Vec2(0.f, 0.f);
}

void CPlayerComponent::ClipVelocityToObstacles(const Vec3& actualVelocity, float frameTime)
{
	// Without this, running into a wall would store speed and release it at the end of the wall
	const Vec2 actual(actualVelocity.x, actualVelocity.y);
	const bool isBlocked = (m_velocity - actual).GetLength() > kBlockedSpeedGap && actual.GetLength() < m_velocity.GetLength();

	m_blockedTime = isBlocked ? m_blockedTime + frameTime : 0.f;
	if (m_blockedTime >= kBlockedTime)
		m_velocity = MoveTowards(actual, m_velocity, kBlockedSpeedGap);
}

void CPlayerComponent::UpdateGroundVelocity(const Vec2& wishDirection, float frameTime)
{
	if (wishDirection.GetLength() <= 0.f)
	{
		m_velocity = MoveTowards(m_velocity, Vec2(0.f, 0.f), m_groundFriction * frameTime);
		return;
	}

	// Speed gained above the run speed fades slowly instead of being cut
	const float targetSpeed = std::max(m_maxRunSpeed, m_velocity.GetLength() - m_overspeedFriction * frameTime);
	m_velocity = MoveTowards(m_velocity, wishDirection * targetSpeed, m_groundAcceleration * frameTime);
}

void CPlayerComponent::UpdateAirVelocity(const Vec2& wishDirection, float frameTime)
{
	// No input keeps the momentum, and steering never raises it above the current speed
	const float maxSpeed = std::max(m_maxRunSpeed, m_velocity.GetLength());
	m_velocity = m_velocity + wishDirection * (m_airAcceleration * frameTime);

	const float speed = m_velocity.GetLength();
	if (speed > maxSpeed)
		m_velocity = m_velocity * (maxSpeed / speed);
}

void CPlayerComponent::Camera()
{
	Ang3 rotationAngle = CCamera::CreateAnglesYPR(Matrix33(m_lookOrientation));
	rotationAngle.x += m_mouseDeltaRotation.x * m_rotationSpeed;
	rotationAngle.y = CLAMP(rotationAngle.y + m_mouseDeltaRotation.y * m_rotationSpeed, m_rotationLimitsMinPitch, m_rotationLimitsMaxPitch);
	rotationAngle.z = 0;
	m_lookOrientation = Quat(CCamera::CreateOrientationYPR(rotationAngle));

	Ang3 yawAngle = CCamera::CreateAnglesYPR(Matrix33(m_lookOrientation));
	yawAngle.y = 0;
	const Quat finalYaw = Quat(CCamera::CreateOrientationYPR(yawAngle));
	m_pEntity->SetRotation(finalYaw);

	Ang3 pitchAngle = CCamera::CreateAnglesYPR(Matrix33(m_lookOrientation));
	pitchAngle.x = 0;
	Matrix34 finalCamMatrix;
	finalCamMatrix.SetTranslation(m_pCameraComponent->GetTransformMatrix().GetTranslation());
	Matrix33 camRotation = CCamera::CreateOrientationYPR(pitchAngle);
	finalCamMatrix.SetRotation33(camRotation);
	m_pCameraComponent->SetTransformMatrix(finalCamMatrix);
}

bool CPlayerComponent::TryJump(bool isGrounded)
{
	if (m_jumpBufferTimer <= 0.f)
		return false;

	if (isGrounded || m_coyoteTimer > 0.f)
	{
		Jump(m_jumpHeight);
		return true;
	}

	if (m_airJumpsLeft > 0)
	{
		--m_airJumpsLeft;
		Jump(m_airJumpHeight);
		return true;
	}

	return false;
}

void CPlayerComponent::Jump(float height)
{
	m_jumpBufferTimer = 0.f;
	m_coyoteTimer = 0.f;
	m_takeoffTimer = kTakeoffTime;

	ApplyGravity(m_riseGravity);

	// iJump = 1 sets the velocity instantly: the double jump cancels the fall and keeps the horizontal momentum
	pe_action_move move;
	move.iJump = 1;
	move.dir = Vec3(m_velocity.x, m_velocity.y, sqrtf(2.f * m_riseGravity * height));
	m_pEntity->GetPhysics()->Action(&move);
}

void CPlayerComponent::ApplyGravity(float gravity)
{
	if (gravity == m_appliedGravity)
		return;

	// The acceleration curves live in this component, so the physics must follow the requested velocity exactly
	pe_player_dynamics dynamics;
	dynamics.gravity = Vec3(0.f, 0.f, -gravity);
	dynamics.kInertia = 0.f;
	dynamics.kInertiaAccel = 0.f;
	dynamics.kAirControl = 1.f;
	dynamics.kAirResistance = 0.f;
	if (m_pEntity->GetPhysics()->SetParams(&dynamics))
		m_appliedGravity = gravity;
}

void CPlayerComponent::Reset()
{
	m_inputForward = m_inputBack = m_inputRight = m_inputLeft = 0.f;
	m_velocity = ZERO;
	m_blockedTime = 0.f;
	m_coyoteTimer = 0.f;
	m_jumpBufferTimer = 0.f;
	m_takeoffTimer = 0.f;
	m_airJumpsLeft = 0;
	m_appliedGravity = 0.f; // The physics may have been rebuilt: send the parameters again
	m_mouseDeltaRotation = ZERO;
	m_lookOrientation = IDENTITY;

	Matrix34 camDefaultMatrix;
	camDefaultMatrix.SetTranslation(m_cameraDefaultPos);
	camDefaultMatrix.SetRotation33(Matrix33(m_pEntity->GetWorldRotation()));
	m_pCameraComponent->SetTransformMatrix(camDefaultMatrix);
}
